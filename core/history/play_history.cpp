// SPDX-License-Identifier: GPL-3.0-or-later
#include "history/play_history.h"
#include "files/media_generation.h"
#include "io/one-pass-io.h"
#include "library/sqlite_store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSet>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace iput::core {
using namespace Qt::StringLiterals;
using detail::SqliteStore;

struct PlaySnapshotData {
    PlaySongIndex keys;
    QHash<QString, QHash<quint64, qint64>> tracks;
    QHash<QString, QHash<qint64, PlayStats>> devices;
    QHash<qint64, PlayStats> songs;
};

namespace {
void addStats(PlayStats &total, const PlayStats &stats) {
    total.plays += stats.plays;
    total.skips += stats.skips;
    total.lastPlayed = std::max(total.lastPlayed, stats.lastPlayed);
    total.lastSkipped = std::max(total.lastSkipped, stats.lastSkipped);
    total.added = std::max(total.added, stats.added);
}

struct StoredPlays {
    QString guid;
    quint64 dbid = 0;
    qint64 song = 0;
    PlayCounters totals;
};

constexpr auto schema =
    "CREATE TABLE songs(id INTEGER PRIMARY KEY);"
    "CREATE TABLE song_keys(kind TEXT NOT NULL,key TEXT NOT NULL,duration_ms INTEGER NOT NULL,"
    "song INTEGER NOT NULL REFERENCES songs(id),PRIMARY KEY(kind,key,duration_ms));"
    "CREATE INDEX song_keys_lookup ON song_keys(kind,key);"
    "CREATE TABLE device_tracks(guid TEXT NOT NULL,dbid TEXT NOT NULL,"
    "song INTEGER NOT NULL REFERENCES songs(id),counter_plays INTEGER NOT NULL,"
    "counter_skips INTEGER NOT NULL,plays INTEGER NOT NULL,skips INTEGER NOT NULL,"
    "last_played INTEGER NOT NULL,last_skipped INTEGER NOT NULL,rating INTEGER NOT NULL,"
    "added INTEGER NOT NULL,seen_at INTEGER NOT NULL,PRIMARY KEY(guid,dbid));"
    "CREATE TABLE history(id INTEGER PRIMARY KEY,guid TEXT NOT NULL,dbid TEXT NOT NULL,"
    "song INTEGER NOT NULL REFERENCES songs(id),from_time INTEGER,to_time INTEGER NOT NULL,"
    "plays INTEGER NOT NULL,skips INTEGER NOT NULL,last_played INTEGER NOT NULL,"
    "last_skipped INTEGER NOT NULL,rating INTEGER NOT NULL,is_start INTEGER NOT NULL);"
    "PRAGMA user_version=1;";

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

bool createHistoryFile(const QString &path, QString *error) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return fail(error, u"Cannot create play history directory"_s);
    const int fd = ::open(QFile::encodeName(path).constData(),
                          O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0)
        return ::close(fd) == 0 || fail(error, u"Cannot close new play history"_s);
    return errno == EEXIST || fail(error, u"Cannot create play history"_s);
}

int historyVersion(const SqliteStore &db) {
    auto version = db.prepare("PRAGMA user_version");
    return version && sqlite3_step(version.get()) == SQLITE_ROW
               ? sqlite3_column_int(version.get(), 0)
               : -1;
}

std::unique_ptr<SqliteStore> openHistory(const QString &path, bool write, QString *error,
                                         bool diagnose = true) {
    if (error)
        error->clear();
    if (write && !createHistoryFile(path, error))
        return {};
    auto db = std::make_unique<SqliteStore>(path, !write);
    const int version = historyVersion(*db);
    if (!db->isOpen() || version < 0) {
        fail(error, diagnose ? db->error() : u"Cannot open play history"_s);
        return {};
    }
    if (version > 1 || (!write && version != 1)) {
        fail(error, u"Unsupported play history version"_s);
        return {};
    }
    if (write && !QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner)) {
        fail(error, u"Cannot secure play history permissions"_s);
        return {};
    }
    return db;
}

bool startObservation(const SqliteStore &db) {
    return db.exec("BEGIN IMMEDIATE") && (historyVersion(db) == 1 || db.exec(schema));
}

std::optional<PlaySongIndex> readKeys(const SqliteStore &db) {
    auto query = db.prepare("SELECT kind,key,duration_ms,song FROM song_keys ORDER BY song");
    PlaySongIndex keys;
    int rc = SQLITE_ERROR;
    while (query && (rc = sqlite3_step(query.get())) == SQLITE_ROW)
        rememberPlayKey(keys, {SqliteStore::text(query.get(), 0), SqliteStore::text(query.get(), 1),
                               sqlite3_column_int64(query.get(), 2),
                               sqlite3_column_int64(query.get(), 3)});
    return rc == SQLITE_DONE ? std::optional(std::move(keys)) : std::nullopt;
}

std::optional<QMap<quint64, StoredPlays>> readTracks(const SqliteStore &db, const QString &guid) {
    auto query = db.prepare("SELECT guid,dbid,song,counter_plays,counter_skips,plays,skips,"
                            "last_played,last_skipped,rating,added,seen_at FROM device_tracks "
                            "WHERE guid=?");
    if (!query || !SqliteStore::bind(query.get(), 1, guid))
        return std::nullopt;
    QMap<quint64, StoredPlays> rows;
    int rc = SQLITE_ERROR;
    while (query && (rc = sqlite3_step(query.get())) == SQLITE_ROW) {
        auto *s = query.get();
        TrackPlays counter{quint32(sqlite3_column_int64(s, 3)), quint32(sqlite3_column_int64(s, 4)),
                           sqlite3_column_int64(s, 7),          sqlite3_column_int64(s, 8),
                           sqlite3_column_int64(s, 10),         sqlite3_column_int(s, 9)};
        const auto dbid = SqliteStore::text(s, 1).toULongLong();
        rows.insert(dbid, {guid,
                           dbid,
                           sqlite3_column_int64(s, 2),
                           {counter, quint64(sqlite3_column_int64(s, 5)),
                            quint64(sqlite3_column_int64(s, 6)), sqlite3_column_int64(s, 11)}});
    }
    return rc == SQLITE_DONE ? std::optional(std::move(rows)) : std::nullopt;
}

bool addKey(const SqliteStore &db, const PlaySongKey &key) {
    auto stmt = db.prepare("INSERT OR IGNORE INTO song_keys VALUES(?,?,?,?)");
    return stmt && SqliteStore::bind(stmt.get(), 1, key.kind) &&
           SqliteStore::bind(stmt.get(), 2, key.key) &&
           SqliteStore::bind(stmt.get(), 3, key.durationMs) &&
           SqliteStore::bind(stmt.get(), 4, key.song) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

std::optional<qint64> newSong(const SqliteStore &db) {
    if (!db.exec("INSERT INTO songs DEFAULT VALUES"))
        return std::nullopt;
    auto query = db.prepare("SELECT last_insert_rowid()");
    return query && sqlite3_step(query.get()) == SQLITE_ROW
               ? std::optional(sqlite3_column_int64(query.get(), 0))
               : std::nullopt;
}

bool saveObservation(const SqliteStore &db, const QString &guid, const DatabaseTrack &track,
                     qint64 song, const std::optional<PlayCounters> &previous, qint64 seenAt,
                     PlayObservationMode mode) {
    const auto counted = countPlays(previous, track.plays, mode);
    const auto &p = track.plays;
    auto stmt = db.prepare("INSERT OR REPLACE INTO device_tracks VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
    if (!stmt || !SqliteStore::bind(stmt.get(), 1, guid) ||
        !SqliteStore::bind(stmt.get(), 2, QString::number(track.dbid)) ||
        !SqliteStore::bind(stmt.get(), 3, song) ||
        !SqliteStore::bind(stmt.get(), 4, qint64(p.plays)) ||
        !SqliteStore::bind(stmt.get(), 5, qint64(p.skips)) ||
        !SqliteStore::bind(stmt.get(), 6, qint64(counted.plays)) ||
        !SqliteStore::bind(stmt.get(), 7, qint64(counted.skips)) ||
        !SqliteStore::bind(stmt.get(), 8, p.lastPlayed) ||
        !SqliteStore::bind(stmt.get(), 9, p.lastSkipped) ||
        !SqliteStore::bind(stmt.get(), 10, qint64(p.rating)) ||
        !SqliteStore::bind(stmt.get(), 11, p.added) || !SqliteStore::bind(stmt.get(), 12, seenAt) ||
        sqlite3_step(stmt.get()) != SQLITE_DONE)
        return false;
    if (!counted.record)
        return true;
    auto event =
        db.prepare("INSERT INTO history(guid,dbid,song,from_time,to_time,plays,skips,"
                   "last_played,last_skipped,rating,is_start) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
    return event && SqliteStore::bind(event.get(), 1, guid) &&
           SqliteStore::bind(event.get(), 2, QString::number(track.dbid)) &&
           SqliteStore::bind(event.get(), 3, song) &&
           (!previous || SqliteStore::bind(event.get(), 4, previous->seenAt)) &&
           SqliteStore::bind(event.get(), 5, seenAt) &&
           SqliteStore::bind(event.get(), 6, qint64(counted.newPlays)) &&
           SqliteStore::bind(event.get(), 7, qint64(counted.newSkips)) &&
           SqliteStore::bind(event.get(), 8, p.lastPlayed) &&
           SqliteStore::bind(event.get(), 9, p.lastSkipped) &&
           SqliteStore::bind(event.get(), 10, qint64(p.rating)) &&
           SqliteStore::bind(event.get(), 11, qint64(counted.isStart)) &&
           sqlite3_step(event.get()) == SQLITE_DONE;
}

bool saveMissingKeys(const QString &path, const QList<PlaySongKey> &missing, QString *error,
                     bool *changed) {
    if (missing.isEmpty())
        return true;
    auto db = openHistory(path, true, error);
    if (!db)
        return false;
    auto rollback = qScopeGuard([&] { db->exec("ROLLBACK"); });
    if (!startObservation(*db))
        return fail(error, db->error());
    // Another device worker may have added a key since the read-only check.
    auto keys = readKeys(*db);
    if (!keys)
        return fail(error, db->error());
    bool added = false;
    for (const auto &key : missing) {
        if (rememberPlayKey(*keys, key)) {
            if (!addKey(*db, key))
                return fail(error, db->error());
            added = true;
        }
    }
    if (!db->exec("COMMIT"))
        return fail(error, db->error());
    rollback.dismiss();
    if (changed)
        *changed = added;
    return true;
}

} // namespace

bool shouldObserveBeforeRollback(const QString &devicePlayCounts, const QString &backupPlayCounts) {
    const OpenMediaGeneration current(devicePlayCounts, true), saved(backupPlayCounts, true);
    if (!current.identity || !saved.identity || current.identity->size != saved.identity->size)
        return true;
    QFile previous;
    if (!previous.open(saved.descriptor(), QIODevice::ReadOnly, QFileDevice::DontCloseHandle))
        return true;
    const bool same =
        streamRange(current.descriptor(), 0, current.identity->size, [&](QByteArrayView chunk) {
            return QByteArrayView(previous.read(chunk.size())) == chunk;
        });
    return !same || !current.unchanged() || !saved.unchanged();
}

CountedPlays countPlays(const std::optional<PlayCounters> &previous, const TrackPlays &observed,
                        PlayObservationMode mode) {
    if (previous && mode == PlayObservationMode::RestoreBaseline)
        return {previous->plays, previous->skips};
    const auto plays = previous ? previous->counter.plays : 0;
    const auto skips = previous ? previous->counter.skips : 0;
    const auto newPlays = observed.plays > plays ? observed.plays - plays : 0;
    const auto newSkips = observed.skips > skips ? observed.skips - skips : 0;
    const bool record = newPlays || newSkips ||
                        (previous ? observed.rating != previous->counter.rating
                                  : observed.rating || observed.lastPlayed || observed.lastSkipped);
    return {(previous ? previous->plays : 0) + newPlays,
            (previous ? previous->skips : 0) + newSkips,
            newPlays,
            newSkips,
            record,
            !previous};
}

QString playTagsKey(const TrackTags &tags) {
    const auto normalized = [](const QString &text) {
        return text.trimmed().toCaseFolded().normalized(QString::NormalizationForm_C);
    };
    const auto title = normalized(tags.title), artist = normalized(tags.artist());
    if (title.isEmpty() || artist.isEmpty())
        return {};
    return QString::fromUtf8(
        QJsonDocument(QJsonArray{int(tags.kind), title, artist, normalized(tags.album)})
            .toJson(QJsonDocument::Compact));
}

bool rememberPlayKey(PlaySongIndex &index, const PlaySongKey &key) {
    auto &lengths = index[key.kind][key.key];
    if (lengths.contains(key.durationMs))
        return false; // Existing keys, including conflicts, keep their owner.
    lengths.insert(key.durationMs, key.song);
    return true;
}

qint64 resolvePlaySong(qint64 deviceSong, const QStringList &libraryIds, const TrackTags &tags,
                       qint64 durationMs, const PlaySongIndex &keys) {
    if (deviceSong)
        return deviceSong;
    const auto library = keys.constFind(u"library"_s);
    if (library != keys.cend()) {
        for (const auto &id : libraryIds) {
            const auto entry = library->constFind(id);
            if (entry != library->cend())
                return entry->value(0);
        }
    }
    const auto tagKey = playTagsKey(tags);
    qint64 closest = 3001, song = 0;
    const auto tagsIndex = keys.constFind(u"tags"_s);
    if (tagKey.isEmpty() || tagsIndex == keys.cend())
        return 0;
    const auto lengths = tagsIndex->constFind(tagKey);
    if (lengths == tagsIndex->cend())
        return 0;
    for (auto it = lengths->lowerBound(std::max(qint64(0), durationMs - 3000));
         it != lengths->cend() && it.key() - durationMs <= 3000; ++it) {
        const auto distance = std::abs(it.key() - durationMs);
        if (distance < closest || (distance == closest && it.value() < song)) {
            closest = distance;
            song = it.value();
        }
    }
    return song;
}

PlayHistory::PlayHistory(QString path) : m_path(std::move(path)) {}

PlaySnapshot::PlaySnapshot() = default;
PlaySnapshot::PlaySnapshot(std::shared_ptr<const PlaySnapshotData> data)
    : m_data(std::move(data)) {}

PlayStats PlaySnapshot::libraryPlays(const QString &libraryId, const TrackTags &tags,
                                     qint64 durationMs) const {
    if (!m_data)
        return {};
    const auto song = resolvePlaySong(0, {libraryId}, tags, durationMs, m_data->keys);
    return m_data->songs.value(song);
}

PlayStats PlaySnapshot::devicePlays(const QString &guid, quint64 dbid,
                                    const QStringList &libraryIds) const {
    if (!m_data)
        return {};
    const auto tracks = m_data->tracks.constFind(guid);
    const auto exact = tracks == m_data->tracks.cend() ? 0 : tracks->value(dbid);
    const auto song = resolvePlaySong(exact, libraryIds, {}, 0, m_data->keys);
    const auto device = m_data->devices.constFind(guid);
    return device == m_data->devices.cend() ? PlayStats{} : device->value(song);
}

std::optional<PlaySnapshot> PlayHistory::snapshot(QString *error) const {
    if (error)
        error->clear();
    if (!QFileInfo::exists(m_path))
        return PlaySnapshot{};
    const auto db = openHistory(m_path, false, error, false);
    if (!db)
        return std::nullopt;
    auto rollback = qScopeGuard([&] { db->exec("ROLLBACK"); });
    if (!db->exec("BEGIN")) {
        fail(error, u"Cannot start play history snapshot"_s);
        return std::nullopt;
    }
    auto keys = readKeys(*db);
    auto query = db->prepare("SELECT guid,dbid,song,plays,skips,last_played,last_skipped,added "
                             "FROM device_tracks");
    if (!keys || !query) {
        fail(error, u"Cannot read play history snapshot"_s);
        return std::nullopt;
    }
    auto data = std::make_shared<PlaySnapshotData>();
    data->keys = std::move(*keys);
    int rc;
    while ((rc = sqlite3_step(query.get())) == SQLITE_ROW) {
        const auto guid = SqliteStore::text(query.get(), 0);
        const auto dbid = SqliteStore::text(query.get(), 1).toULongLong();
        const auto song = sqlite3_column_int64(query.get(), 2);
        const PlayStats stats{
            quint64(sqlite3_column_int64(query.get(), 3)),
            quint64(sqlite3_column_int64(query.get(), 4)), sqlite3_column_int64(query.get(), 5),
            sqlite3_column_int64(query.get(), 6), sqlite3_column_int64(query.get(), 7)};
        data->tracks[guid].insert(dbid, song);
        addStats(data->devices[guid][song], stats);
        addStats(data->songs[song], stats);
    }
    if (rc != SQLITE_DONE || !db->exec("COMMIT")) {
        fail(error, u"Cannot finish play history snapshot"_s);
        return std::nullopt;
    }
    rollback.dismiss();
    return PlaySnapshot(std::move(data));
}

bool PlayHistory::hasDevice(const QString &guid) const {
    if (!QFileInfo::exists(m_path))
        return false;
    const auto db = openHistory(m_path, false, nullptr);
    auto query = db ? db->prepare("SELECT 1 FROM device_tracks WHERE guid=? LIMIT 1")
                    : SqliteStore::Statement(nullptr, sqlite3_finalize);
    return query && SqliteStore::bind(query.get(), 1, guid) &&
           sqlite3_step(query.get()) == SQLITE_ROW;
}

bool PlayHistory::observe(const QString &guid, const QList<DatabaseTrack> &tracks,
                          const QMap<quint64, QStringList> &libraryIds, qint64 seenAt,
                          QString *error, bool *changed, PlayObservationMode mode) const {
    if (changed)
        *changed = false;
    auto db = openHistory(m_path, true, error);
    if (!db)
        return false;
    auto rollback = qScopeGuard([&] { db->exec("ROLLBACK"); });
    if (!startObservation(*db))
        return fail(error, db->error());
    auto keys = readKeys(*db);
    const auto previous = readTracks(*db, guid);
    if (!keys || !previous)
        return fail(error, db->error());
    bool visibleChange = false;
    QSet<quint64> seen;
    for (const auto &track : tracks) {
        if (guid.isEmpty() || !track.dbid || seen.contains(track.dbid))
            return fail(error, u"Invalid play observation identity"_s);
        seen.insert(track.dbid);
        const auto old = previous->constFind(track.dbid);
        auto song =
            resolvePlaySong(old == previous->cend() ? 0 : old->song, libraryIds.value(track.dbid),
                            track.tags, track.durationMs, *keys);
        if (!song) {
            const auto created = newSong(*db);
            if (!created)
                return fail(error, db->error());
            song = *created;
        }
        QList<PlaySongKey> current;
        for (const auto &id : libraryIds.value(track.dbid))
            if (!id.isEmpty())
                current.append({u"library"_s, id, 0, song});
        const auto tags = playTagsKey(track.tags);
        if (!tags.isEmpty())
            current.append({u"tags"_s, tags, track.durationMs, song});
        for (const auto &key : current) {
            if (rememberPlayKey(*keys, key)) {
                if (!addKey(*db, key))
                    return fail(error, db->error());
                visibleChange = true;
            }
        }
        const auto counted = countPlays(
            old == previous->cend() ? std::nullopt : std::optional(old->totals), track.plays, mode);
        visibleChange |= old == previous->cend() || counted.record ||
                         old->totals.counter.lastPlayed != track.plays.lastPlayed ||
                         old->totals.counter.lastSkipped != track.plays.lastSkipped ||
                         old->totals.counter.rating != track.plays.rating ||
                         old->totals.counter.added != track.plays.added;
        if (!saveObservation(*db, guid, track, song,
                             old == previous->cend() ? std::nullopt : std::optional(old->totals),
                             seenAt, mode))
            return fail(error, db->error());
    }
    if (!db->exec("COMMIT"))
        return fail(error, db->error());
    rollback.dismiss();
    if (changed)
        *changed = visibleChange;
    return true;
}

bool PlayHistory::linkLibraryIds(const QString &guid, const QMap<quint64, QStringList> &libraryIds,
                                 QString *error, bool *changed) const {
    if (changed)
        *changed = false;
    if (error)
        error->clear();
    if (libraryIds.isEmpty() || !QFileInfo::exists(m_path))
        return true;
    auto db = openHistory(m_path, false, error);
    if (!db)
        return false;
    auto keys = readKeys(*db);
    const auto tracks = readTracks(*db, guid);
    if (!keys || !tracks)
        return fail(error, db->error());
    QList<PlaySongKey> missing;
    for (auto it = libraryIds.cbegin(); it != libraryIds.cend(); ++it) {
        const auto track = tracks->constFind(it.key());
        if (track == tracks->cend())
            continue;
        for (const auto &id : it.value()) {
            const PlaySongKey key{u"library"_s, id, 0, track->song};
            if (!id.isEmpty() && rememberPlayKey(*keys, key))
                missing.append(key);
        }
    }
    db.reset();
    return saveMissingKeys(m_path, missing, error, changed);
}

bool PlayHistory::migrateLibraryIds(const QMap<QString, QString> &editedIds, QString *error,
                                    bool *changed) const {
    if (changed)
        *changed = false;
    if (error)
        error->clear();
    if (editedIds.isEmpty() || !QFileInfo::exists(m_path))
        return true;
    // Most operations have nothing to migrate. Do not start a write transaction for them.
    auto db = openHistory(m_path, false, error);
    if (!db)
        return false;
    auto keys = readKeys(*db);
    if (!keys)
        return fail(error, db->error());
    QList<PlaySongKey> missing;
    const auto library = keys->constFind(u"library"_s);
    if (library != keys->cend()) {
        for (auto it = editedIds.cbegin(); it != editedIds.cend(); ++it) {
            const auto old = library->constFind(it.key());
            if (old != library->cend() && !it.value().isEmpty() && !library->contains(it.value()))
                missing.append({u"library"_s, it.value(), 0, old->value(0)});
        }
    }
    db.reset();
    return saveMissingKeys(m_path, missing, error, changed);
}

} // namespace iput::core
