// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/probe_cache.h"
#include "files/media_generation.h"
#include "library/sqlite_store.h"
#include "media/primary_stream.h"
#include "media/probe.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include <type_traits>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;
using detail::SqliteStore;

// Bump when the payload or the underlying probe rules change.
constexpr qint64 SchemaVersion = 1;

template <typename T> QJsonValue encodeValue(const T &value) {
    if constexpr (std::is_enum_v<T>)
        return static_cast<int>(value);
    else if constexpr (std::is_same_v<T, Ratio>)
        return QJsonArray{value.numerator, value.denominator};
    else if constexpr (std::is_same_v<T, std::optional<bool>>)
        return value ? QJsonValue(*value) : QJsonValue(QJsonValue::Null);
    else
        return QJsonValue(value);
}

template <typename T> T decodeValue(const QJsonValue &value) {
    if constexpr (std::is_enum_v<T>)
        return static_cast<T>(value.toInt());
    else if constexpr (std::is_same_v<T, Ratio>)
        return {value.toArray().at(0).toInt(), value.toArray().at(1).toInt()};
    else if constexpr (std::is_same_v<T, std::optional<bool>>)
        return value.isBool() ? std::optional<bool>(value.toBool()) : std::nullopt;
    else if constexpr (std::is_same_v<T, bool>)
        return value.toBool();
    else if constexpr (std::is_same_v<T, QString>)
        return value.toString();
    else if constexpr (std::is_same_v<T, int>)
        return value.toInt();
    else
        return value.toInteger();
}

// Define the stored fields once, so encoding and decoding stay in lockstep.
template <typename Stream, typename Field> void streamFields(Stream &s, Field field) {
    field(u"index"_s, s.index);
    field(u"type"_s, s.type);
    field(u"codec"_s, s.codec);
    field(u"profile"_s, s.profile);
    field(u"isDefault"_s, s.isDefault);
    field(u"attachedPicture"_s, s.attachedPicture);
    field(u"auxiliaryStill"_s, s.auxiliaryStill);
    field(u"bitRate"_s, s.bitRate);
    field(u"width"_s, s.width);
    field(u"height"_s, s.height);
    field(u"sampleAspectRatio"_s, s.sampleAspectRatio);
    field(u"rotationDegrees"_s, s.rotationDegrees);
    field(u"maxFrameRate"_s, s.maxFrameRate);
    field(u"level"_s, s.level);
    field(u"pixelFormat"_s, s.pixelFormat);
    field(u"fieldOrder"_s, s.fieldOrder);
    field(u"hasBFrames"_s, s.hasBFrames);
    field(u"peakBitRate"_s, s.peakBitRate);
    field(u"channels"_s, s.channels);
    field(u"channelLayout"_s, s.channelLayout);
    field(u"sampleRate"_s, s.sampleRate);
    field(u"mpegVersion"_s, s.mpegVersion);
    field(u"mpegLayer"_s, s.mpegLayer);
}

QJsonObject encodeResult(const ProbeResult &probe) {
    QJsonArray streams;
    for (const auto &stream : probe.streams) {
        QJsonObject object;
        streamFields(stream, [&object](const QString &key, const auto &value) {
            object.insert(key, encodeValue(value));
        });
        streams.append(object);
    }
    // The request path and size are supplied by the cache key, not the payload.
    return {{u"container"_s, encodeValue(probe.container)},
            {u"durationMs"_s, probe.durationMs},
            {u"ordinaryUnencryptedMp4"_s, encodeValue(probe.ordinaryUnencryptedMp4)},
            {u"streams"_s, streams}};
}

bool cacheable(const ProbeResult &result) {
    if (result.container <= Container::Unknown || result.container > Container::Other ||
        result.streams.isEmpty())
        return false;
    const auto video = selectPrimaryStream(result, StreamType::Video);
    // Retry incomplete probes rather than persisting a transient ffprobe failure.
    return !video || video->maxFrameRate.denominator > 0;
}

std::optional<ProbeResult> decodeResult(const QByteArray &bytes, const QFileInfo &file) {
    const auto object = QJsonDocument::fromJson(bytes).object();
    ProbeResult result;
    result.inputPath = file.absoluteFilePath();
    result.sizeBytes = file.size();
    result.container = decodeValue<Container>(object.value(u"container"_s));
    result.durationMs = object.value(u"durationMs"_s).toInteger();
    result.ordinaryUnencryptedMp4 =
        decodeValue<std::optional<bool>>(object.value(u"ordinaryUnencryptedMp4"_s));
    for (const auto &entry : object.value(u"streams"_s).toArray()) {
        const auto fields = entry.toObject();
        ProbeStream stream;
        streamFields(stream, [&fields](const QString &key, auto &value) {
            value = decodeValue<std::remove_reference_t<decltype(value)>>(fields.value(key));
        });
        result.streams.append(stream);
    }
    if (encodeResult(result) != object || !cacheable(result))
        return std::nullopt;
    return result;
}

struct CacheKey {
    QString path;
    std::optional<FileGeneration> file;
    QString toolVersion;
    bool operator==(const CacheKey &) const = default;
};

CacheKey cacheKey(const QFileInfo &file, const QString &toolVersion) {
    return {file.canonicalFilePath(), FileGeneration::read(file.filePath()), toolVersion};
}

bool bindKey(sqlite3_stmt *statement, const CacheKey &key) {
    const auto &file = *key.file;
    const auto generation = u"%1:%2:%3:%4:%5:%6:%7"_s.arg(file.device)
                                .arg(file.inode)
                                .arg(file.size)
                                .arg(file.mtimeSeconds)
                                .arg(file.mtimeNs)
                                .arg(file.ctimeSeconds)
                                .arg(file.ctimeNs);
    return SqliteStore::bind(statement, 1, key.path) &&
           SqliteStore::bind(statement, 2, generation) &&
           SqliteStore::bind(statement, 3, key.toolVersion) &&
           SqliteStore::bind(statement, 4, SchemaVersion);
}

ProbeResult cachedProbeForGeneration(const QString &dbPath, const QString &filePath,
                                     const QString &descriptorPath,
                                     const std::function<ProbeResult(const QString &)> &probeFn,
                                     const QString &version) {
    const QFileInfo file(filePath);
    const auto probe = [&] {
        auto result = probeFn(descriptorPath);
        if (!result.inputPath.isEmpty())
            result.inputPath = file.absoluteFilePath();
        return result;
    };
    const CacheKey key = cacheKey(file, version);
    if (dbPath.isEmpty() || key.path.isEmpty() || !key.file || version.isEmpty() ||
        FileGeneration::read(descriptorPath) != key.file ||
        !QDir().mkpath(QFileInfo(dbPath).absolutePath()))
        return probe();
    const SqliteStore db(dbPath);
    if (!db.isOpen() ||
        !db.exec("CREATE TABLE IF NOT EXISTS probe_generations(path TEXT PRIMARY KEY, "
                 "file_generation TEXT NOT NULL, tool_version TEXT NOT NULL, "
                 "version INTEGER NOT NULL, payload BLOB NOT NULL)"))
        return probe();
    {
        const auto stmt = db.prepare("SELECT payload FROM probe_generations WHERE path=?1 AND "
                                     "file_generation=?2 AND tool_version=?3 AND version=?4");
        if (stmt && bindKey(stmt.get(), key) && sqlite3_step(stmt.get()) == SQLITE_ROW)
            if (auto hit = decodeResult(SqliteStore::blob(stmt.get(), 0), file))
                if (cacheKey(QFileInfo(filePath), version) == key)
                    return *hit;
    }
    auto result = probe();
    if (cacheable(result) && cacheKey(QFileInfo(filePath), version) == key &&
        FileGeneration::read(descriptorPath) == key.file) {
        const auto stmt =
            db.prepare("INSERT OR REPLACE INTO probe_generations VALUES(?1,?2,?3,?4,?5)");
        const auto payload = QJsonDocument(encodeResult(result)).toJson(QJsonDocument::Compact);
        if (stmt && bindKey(stmt.get(), key) && SqliteStore::bind(stmt.get(), 5, payload))
            sqlite3_step(stmt.get());
    }
    return result;
}

} // namespace

ProbeResult cachedProbe(const QString &dbPath, const QString &filePath,
                        const std::function<ProbeResult(const QString &)> &probeFn) {
    return cachedProbeForGeneration(dbPath, filePath, filePath, probeFn, u"injected reader"_s);
}

ProbeResult probeWithDefaultCache(const QString &filePath, std::optional<MediaError> *error,
                                  const MediaProcess &media) {
    const OpenMediaGeneration opened(filePath);
    return probeWithDefaultCache(filePath, opened.identity ? opened.descriptorPath() : filePath,
                                 error, media);
}

ProbeResult probeWithDefaultCache(const QString &filePath, const QString &descriptorPath,
                                  std::optional<MediaError> *error, const MediaProcess &media) {
    if (error)
        error->reset();
    const auto base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    const auto dbPath = base.isEmpty() ? QString() : QDir(base).filePath(u"iput/probe-cache.db"_s);
    return cachedProbeForGeneration(
        dbPath, filePath, descriptorPath,
        [&](const QString &path) {
            std::optional<MediaError> failure;
            auto result = probeMedia(path, failure, media);
            if (failure)
                media.logFailure(filePath, *failure);
            if (error)
                *error = std::move(failure);
            return media.cancelled() ? ProbeResult{} : result;
        },
        mediaToolVersion(u"ffprobe"_s, media.cancel));
}

} // namespace iput::core
