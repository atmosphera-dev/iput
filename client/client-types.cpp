// SPDX-License-Identifier: GPL-3.0-or-later
#include "client-types.h"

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
        items.append(Item{row.value("id").toString(),
                          row.value("kind").toString(),
                          row.value("title").toString(),
                          row.value("artist").toString(),
                          row.value("album").toString(),
                          row.value("albumArtist").toString(),
                          row.value("trackNumber").toUInt(),
                          row.value("discNumber").toUInt(),
                          row.value("durationMs").toULongLong(),
                          row.value("sizeBytes").toULongLong(),
                          row.value("count").toUInt(),
                          row.value("state").toString(),
                          row.value("progress", -1.0).toDouble(),
                          row.value("artwork").toString(),
                          row.value("available", true).toBool(),
                          row.value("reason").toString(),
                          row.value("needsInfo").toBool(),
                          row.value("canCleanUp").toBool(),
                          row.value("canEdit").toBool(),
                          row.value("needsInfoReason").toString(),
                          row.value("cleanUpLabel").toString(),
                          row.value("editLabel").toString(),
                          row.value("categoryCleanUpLabel").toString()});
    }
    return items;
}

DeviceBattery decodeDeviceBattery(const QVariantMap &properties) {
    bool ok = false;
    const auto percent = properties.value("BatteryPercent").toInt(&ok);
    if (!ok || percent < 0 || percent > 100)
        return {};
    return {percent, properties.value("BatteryState", QStringLiteral("unknown")).toString(),
            properties.value("BatteryText").toString(),
            properties.value("BatteryDetail").toString(),
            properties.value("BatteryIcon").toString()};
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
            properties.value("SkippedCount").toUInt()};
}

bool isMissingJobReply(const QString &errorName, bool emptyProperties) {
    return errorName == "org.freedesktop.DBus.Error.UnknownObject" ||
           errorName == "org.freedesktop.DBus.Error.UnknownInterface" ||
           errorName == "org.freedesktop.DBus.Error.NameHasNoOwner" ||
           errorName == "org.freedesktop.DBus.Error.ServiceUnknown" ||
           (errorName.isEmpty() && emptyProperties);
}

JobResult unknownJobResult() {
    // Client-only outcome, not a Job1 wire state.
    return {QStringLiteral("finished-unknown"), {}, {}};
}

} // namespace IPut::Client
