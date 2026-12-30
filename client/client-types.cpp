// SPDX-License-Identifier: GPL-3.0-or-later
#include "client-types.h"
#include "iput-dbus-contract.h"

#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <algorithm>
#include <limits>

namespace IPut::Client {

QVariant unpack(const QVariant &value) {
    const auto type = value.metaType();
    if (type == QMetaType::fromType<QDBusVariant>())
        return unpack(value.value<QDBusVariant>().variant());
    if (type == QMetaType::fromType<QDBusObjectPath>())
        return value.value<QDBusObjectPath>().path();
    if (type == QMetaType::fromType<QDBusArgument>()) {
        const auto arg = value.value<QDBusArgument>();
        const auto sig = arg.currentSignature();
        if (sig == "aa{sv}")
            return unpack(QVariant::fromValue(qdbus_cast<DictionaryList>(arg)));
        if (sig == "ao")
            return unpack(QVariant::fromValue(qdbus_cast<QList<QDBusObjectPath>>(arg)));
        if (sig == "a{sv}")
            return unpack(qdbus_cast<QVariantMap>(arg));
        if (sig == "as")
            return qdbus_cast<QStringList>(arg);
    }
    if (type == QMetaType::fromType<QList<QDBusObjectPath>>()) {
        QStringList paths;
        for (const auto &path : value.value<QList<QDBusObjectPath>>())
            paths.append(path.path());
        return paths;
    }
    if (type == QMetaType::fromType<DictionaryList>()) {
        QVariantList rows;
        for (const auto &row : value.value<DictionaryList>())
            rows.append(unpack(row));
        return rows;
    }
    if (type == QMetaType::fromType<QVariantMap>()) {
        auto map = value.toMap();
        for (auto it = map.begin(); it != map.end(); ++it)
            it.value() = unpack(it.value());
        return map;
    }
    return value;
}

void mergeProperties(QVariantMap &snapshot, const QVariantMap &changed,
                     const QStringList &invalidated) {
    for (auto it = changed.cbegin(); it != changed.cend(); ++it)
        snapshot.insert(it.key(), unpack(it.value()));
    for (const auto &key : invalidated)
        snapshot.remove(key);
}

QList<Item> decodeItems(const QVariantList &rows) {
    QList<Item> items;
    items.reserve(rows.size());
    for (const auto &value : rows) {
        const auto row = value.toMap();
        items.append(Item{
            .id = row.value("id").toString(),
            .kind = row.value("kind").toString(),
            .title = row.value("title").toString(),
            .artist = row.value("artist").toString(),
            .album = row.value("album").toString(),
            .albumArtist = row.value("albumArtist").toString(),
            .trackNumber = row.value("trackNumber").toUInt(),
            .discNumber = row.value("discNumber").toUInt(),
            .durationMs = row.value("durationMs").toULongLong(),
            .sizeBytes = row.value("sizeBytes").toULongLong(),
            .count = row.value("count").toUInt(),
            .state = row.value("state").toString(),
            .progress = row.value("progress", -1.0).toDouble(),
            .artwork = row.value("artwork").toString(),
            .available = row.value("available", true).toBool(),
            .reason = row.value("reason").toString(),
            .needsInfo = row.value("needsInfo").toBool(),
            .canCleanUp = row.value("canCleanUp").toBool(),
            .canEdit = row.value("canEdit").toBool(),
            .canFix = row.value("canFix").toBool(),
            .canRemove = row.value("canRemove").toBool(),
            .canTrash = row.value("canTrash").toBool(),
            .needsFix = row.value("needsFix").toBool(),
            .needsInfoReason = row.value("needsInfoReason").toString(),
            .cleanUpLabel = row.value("cleanUpLabel").toString(),
            .editLabel = row.value("editLabel").toString(),
            .categoryCleanUpLabel = row.value("categoryCleanUpLabel").toString(),
            .image = row.value("image").toString(),
            .previewPath = row.value("previewPath").toString(),
            .videoResolution = row.value("videoResolution").toString(),
            .sizeText = row.value("sizeText").toString(),
            .subtitle = row.value("subtitle").toString(),
            .marker = row.value("marker").toString(),
            .markerIcon = row.value("markerIcon").toString(),
            .countText = row.value("countText").toString(),
            .durationText = row.value("durationText").toString(),
            .needsInfoLabel = row.value("needsInfoLabel").toString(),
            .undoToken = row.value("undoToken").toString(),
            .undoLabel = row.value("undoLabel").toString(),
            .editDialogTitle = row.value("editDialogTitle").toString(),
            .unsetTrackLabel = row.value("unsetTrackLabel").toString(),
            .emptyCoverLabel = row.value("emptyCoverLabel").toString(),
            .chooseCoverLabel = row.value("chooseCoverLabel").toString(),
            .path = row.value("path").toString(),
            .displayPath = row.value("displayPath").toString(),
            .openLabel = row.value("openLabel").toString(),
            .folderKind = row.value("folderKind").toString(),
            .kindLabel = row.value("kindLabel").toString(),
            .detail = row.value("detail").toString(),
            .stageIds = row.value("stageIds").toStringList(),
            .memberIds = row.value("memberIds").toStringList(),
            .canPreview = row.value("canPreview").toBool(),
            .video = row.value("video").toBool(),
            .showSize = row.value("showSize").toBool(),
            .showTrackNumber = row.value("showTrackNumber").toBool(),
            .add = row.value("add").toBool(),
            .remove = row.value("remove").toBool(),
            .save = row.value("save").toBool(),
            .canUndo = row.value("canUndo").toBool(),
            .fileName = row.value("fileName").toString(),
            .root = row.value("root").toBool(),
            .musicCount = row.value("musicCount").toUInt(),
            .videoCount = row.value("videoCount").toUInt(),
            .playlistCount = row.value("playlistCount").toUInt(),
            .needsFixCount = row.value("needsFixCount").toUInt(),
            .plays = row.value("plays").toUInt(),
            .lastPlayed = row.value("lastPlayed").toLongLong(),
            .added = row.value("added").toLongLong(),
            .playsText = row.value("playsText").toString(),
            .playsDetail = row.value("playsDetail").toString(),
        });
    }
    return items;
}

BrowseResult decodeBrowseResult(const DictionaryList &rows, const QString &summary) {
    return {decodeItems(unpack(QVariant::fromValue(rows)).toList()), summary};
}

RowMarker presentRowMarker(const Item &row, bool syncing) {
    using namespace Qt::StringLiterals;
    if (row.state == u"queued"_s || (row.state == u"will-be-added"_s && syncing))
        return {u"Queued"_s, u"clock"_s};
    if (row.state == u"will-be-added"_s)
        return {row.marker, u"circle-plus"_s};
    if (row.state == u"on-device"_s)
        return {row.marker, u"device-tablet-check"_s};
    if (row.state == u"added"_s)
        return {row.marker, u"circle-check"_s};
    if (row.state == u"copying"_s)
        return {row.marker, u"transfer"_s};
    if (row.state == u"converting"_s)
        return {row.marker, u"transform"_s};
    if (row.state == u"missing"_s)
        return {u"File missing"_s, u"file-off"_s};
    return {row.marker, row.markerIcon};
}

BrowseRequest browseRequest(const QString &view, const BrowseQuery &query) {
    return {query.parent.isEmpty() && query.groupKind.isEmpty() ? view : QStringLiteral("members"),
            query};
}

QString browseGroupKind(const QString &view) {
    if (view == "albums")
        return QStringLiteral("album");
    if (view == "artists")
        return QStringLiteral("artist");
    if (view == "playlists")
        return QStringLiteral("playlist");
    return {};
}

QVariantMap browseArguments(const BrowseTarget &target, const BrowseQuery &query) {
    QVariantMap arguments;
    if (target.surface == BrowseTarget::Surface::Library && target.device != QDBusObjectPath{})
        arguments.insert("device", QVariant::fromValue(target.device));
    if (!query.parent.isEmpty())
        arguments.insert("parent", query.parent);
    if (query.offset)
        arguments.insert("offset", QVariant::fromValue(*query.offset));
    if (query.limit)
        arguments.insert("limit", QVariant::fromValue(*query.limit));
    if (!query.folder.isEmpty())
        arguments.insert("folder", query.folder);
    if (!query.groupKind.isEmpty())
        arguments.insert("groupKind", query.groupKind);
    if (!query.groupId.isEmpty())
        arguments.insert("groupId", query.groupId);
    if (!query.contentType.isEmpty())
        arguments.insert("contentType", query.contentType);
    if (!query.path.isEmpty())
        arguments.insert("path", query.path);
    if (!query.sort.isEmpty())
        arguments.insert("sort", query.sort);
    return arguments;
}

DeviceBattery decodeDeviceBattery(const QVariantMap &properties) {
    bool ok = false;
    auto percent = properties.value("BatteryPercent").toInt(&ok);
    if (!ok || percent > 100)
        percent = -1;
    const auto state = properties.value("BatteryState", QStringLiteral("unknown")).toString();
    // Without a charge, only a known charging state still carries meaning.
    if (percent < 0 && state != QStringLiteral("charging"))
        return {};
    return {percent, state, percent < 0 ? QString{} : properties.value("BatteryText").toString(),
            properties.value("BatteryDetail").toString(),
            properties.value("BatteryIcon").toString()};
}

DeviceLcd deviceLcd(const QVariantMap &properties, const QVariantMap &activeJob) {
    using namespace Qt::StringLiterals;
    const auto state = properties.value("State").toString();
    if (state == u"safe-to-unplug"_s)
        return {.artwork = u"off"_s};
    if (state == u"new"_s)
        return {u"lit"_s, u"sparkles"_s};
    if (deviceBackingUp(properties, activeJob))
        return {u"lit"_s, u"backup"_s};
    if (state == u"first-connect"_s)
        return {u"lit"_s, u"database-export"_s};
    if (state == u"ejecting"_s)
        return {u"lit"_s, u"player-eject"_s};
    if (state == u"syncing"_s) {
        const auto total = activeJob.value("ItemsTotal").toUInt();
        const auto done = std::min(activeJob.value("ItemsDone").toUInt(), total);
        return {u"lit"_s, u"sync"_s, total ? u"%1 of %2"_s.arg(done).arg(total) : QString{}};
    }
    if (state == u"database-missing"_s || state == u"database-unreadable"_s)
        return {u"lit"_s, u"alert-triangle"_s};
    if (state != u"connected"_s && state != u"ready"_s && state != u"problem"_s)
        return {.artwork = u"unplugged"_s};

    const auto problems = properties.value("Problems").toList();
    for (const auto &problem : problems) {
        if (problem.toMap().value("code") == u"NotEnoughDeviceSpace"_s)
            return {u"lit"_s, u"database-off"_s};
    }
    if (state == u"problem"_s)
        return {u"lit"_s, u"alert-triangle"_s};

    return batteryLcd(decodeDeviceBattery(properties));
}

DeviceLcd batteryLcd(const DeviceBattery &battery) {
    using namespace Qt::StringLiterals;
    if (battery.percent >= 0) {
        auto caption = battery.text;
        if (caption.isEmpty())
            caption = u"%1%"_s.arg(battery.percent);
        return {u"lit"_s, u"battery"_s, caption, battery, battery.detail};
    }
    if (battery.state == u"charging"_s)
        return {u"lit"_s, u"battery-charging"_s, {}, battery, battery.detail};
    // An unknown level must not look like an empty battery.
    return {
        u"lit"_s, u"plug-connected"_s, {}, battery, u"Battery level isn't available over USB"_s};
}

bool deviceBackingUp(const QVariantMap &device, const QVariantMap &activeJob) {
    using namespace Qt::StringLiterals;
    const auto state = device.value("State").toString();
    if (state == u"backup"_s)
        return true;
    const bool attached = state == u"connected"_s || state == u"first-connect"_s ||
                          state == u"ready"_s || state == u"problem"_s;
    return attached && activeJob.value("Kind") == u"backup"_s &&
           activeJob.value("State") == u"running"_s;
}

QVariantMap firstSyncDialog(const QVariantMap &device) {
    using namespace Qt::StringLiterals;
    const auto choice = device.value("FirstSyncChoice").toMap();
    if (choice.isEmpty())
        return {};
    const auto text = [&choice](const char *key, const QString &fallback = {}) {
        const auto value = choice.value(QString::fromLatin1(key)).toString();
        return value.isEmpty() ? fallback : value;
    };
    return {{u"title"_s, text("title", u"First sync on %1"_s.arg(device.value("Name").toString()))},
            {u"backupText"_s, text("backupText")},
            {u"syncText"_s, text("syncText")},
            {u"warningText"_s, text("warningText")},
            {u"backupFirstLabel"_s, text("backupFirstLabel", u"Back up first"_s)},
            {u"syncNowLabel"_s, text("syncNowLabel", u"Sync now"_s)},
            {u"cancelLabel"_s, text("cancelLabel", u"Cancel"_s)}};
}

bool offersFirstSyncChoice(const OperationOutcome &outcome) {
    return outcome.errorCode == QLatin1StringView(iput::dbus::NeedsFirstSyncChoice);
}

bool offersFirstImportChoice(const OperationOutcome &outcome) {
    return outcome.errorCode == QLatin1StringView(iput::dbus::NeedsFirstImportChoice);
}

void FirstImportPrompt::observe(const QVariantMap &device) {
    const auto state = device.value("State").toString();
    const bool eligible = !device.value("NeedsSetup").toBool() && !state.isEmpty() &&
                          state != QStringLiteral("disconnected") &&
                          state != QStringLiteral("safe-to-unplug");
    if (!eligible) {
        m_seenOffer = false;
        m_requested = false;
    }
    m_available = eligible && !device.value("FirstImportChoice").toMap().isEmpty();
    if (m_available && !m_seenOffer) {
        m_seenOffer = true;
        m_requested = true;
    }
}

void FirstImportPrompt::request() {
    m_requested = m_available;
}

void FirstImportPrompt::dismiss() {
    m_requested = false;
}

QString restoreHint(const QVariantMap &device) {
    const auto guid = device.value("Guid").toString();
    if (guid.isEmpty() || device.value("RecoveryAction").toString() != "restore")
        return {};
    return QStringLiteral(
               "Restore from a backup with: iput backups %1, then iput restore %1 <backup>")
        .arg(guid);
}

bool syncEjectLinked(const QVariantMap &device) {
    return device.value("SyncEjectLinked").toBool();
}

bool canSyncAndEject(const QVariantMap &device) {
    return device.value("CanSync").toBool();
}

bool deviceSyncing(const QVariantMap &device, const QVariantMap &activeJob) {
    return device.value("State") == QStringLiteral("syncing") &&
           (device.value("CanStopSync").toBool() ||
            (activeJob.value("Kind") == QStringLiteral("sync") &&
             activeJob.value("State") == QStringLiteral("running")));
}

QString problemDisplayReason(const QVariantMap &row) {
    return row.value("reason", row.value("detail")).toString();
}

QStringList sortedDevicePaths(const ObjectProperties &devices) {
    auto paths = devices.keys();
    std::sort(paths.begin(), paths.end(), [&devices](const QString &left, const QString &right) {
        const auto &lhs = devices.constFind(left).value();
        const auto &rhs = devices.constFind(right).value();
        const auto order = QString::compare(lhs.value("Name").toString(),
                                            rhs.value("Name").toString(), Qt::CaseInsensitive);
        return order == 0 ? left < right : order < 0;
    });
    return paths;
}

QVariantMap libraryQuery(QVariantMap query) {
    // A QML number may arrive as an int or a double. Encode valid pagination
    // values as D-Bus uint32, leaving invalid values for the daemon to reject.
    for (const auto key : {"offset", "limit"}) {
        auto it = query.find(key);
        if (it == query.end())
            continue;
        bool ok = false;
        const auto value = it->toDouble(&ok);
        if (ok && it->metaType().id() != QMetaType::Bool && value >= 0 &&
            value <= std::numeric_limits<uint>::max() && value == static_cast<uint>(value))
            *it = static_cast<uint>(value);
    }
    return query;
}

bool isTerminalJobState(const QString &state) {
    return state == "done" || state == "failed" || state == "cancelled";
}

JobResult jobResultFromProperties(const QVariantMap &properties) {
    const auto state = properties.value("State").toString();
    if (!isTerminalJobState(state) || !properties.contains("ErrorCode") ||
        !properties.contains("Message"))
        return {};
    return {state, properties.value("ErrorCode").toString(), properties.value("Message").toString(),
            properties.value("SkippedCount").toUInt(), properties.value("UndoToken").toString()};
}

bool isMissingJobReply(const QString &errorName, bool emptyProperties) {
    return errorName == "org.freedesktop.DBus.Error.UnknownObject" ||
           errorName == "org.freedesktop.DBus.Error.UnknownInterface" ||
           errorName == "org.freedesktop.DBus.Error.NameHasNoOwner" ||
           errorName == "org.freedesktop.DBus.Error.ServiceUnknown" ||
           (errorName.isEmpty() && emptyProperties);
}

JobResult unknownJobResult() {
    // Client-only outcome, not a Job wire state.
    return {QStringLiteral("finished-unknown"), {}, {}};
}

OperationOutcome jobOutcome(const QString &path, const JobResult &result) {
    return {path,           result.state,        result.errorCode,
            result.message, result.skippedCount, result.undoToken};
}

OperationOutcome intentOutcome(const QString &error, const QString &message, bool sent) {
    if (error.isEmpty())
        return {{}, QStringLiteral("done"), {}, {}};
    const bool unknown =
        sent && (error == iput::dbus::OwnerChanged || error == iput::dbus::InvalidReply ||
                 error == "org.freedesktop.DBus.Error.Disconnected" ||
                 error == "org.freedesktop.DBus.Error.NameHasNoOwner" ||
                 error == "org.freedesktop.DBus.Error.ServiceUnknown" ||
                 error == "org.freedesktop.DBus.Error.NoReply");
    return {{}, unknown ? unknownJobResult().state : QStringLiteral("failed"), error, message};
}

bool operationEffectObserved(const QString &kind, const QVariantMap &device) {
    const auto state = device.value("State").toString();
    if (kind == "setup")
        return state == "ready" && device.contains("NeedsSetup") &&
               !device.value("NeedsSetup").toBool();
    if (kind == "prepare")
        return state == "ready" || state == "new";
    if (kind == "eject")
        return state == "safe-to-unplug";
    // Ready alone cannot prove that a Sync, backup or item edit took effect.
    return false;
}

bool recoveryReplyMatches(const QString &sender, const QString &requestedOwner,
                          const QString &currentOwner, quint64 requestedGeneration,
                          quint64 currentGeneration) {
    return !requestedOwner.isEmpty() && requestedOwner == currentOwner &&
           requestedGeneration == currentGeneration &&
           (sender.isEmpty() || sender == requestedOwner);
}

} // namespace IPut::Client
