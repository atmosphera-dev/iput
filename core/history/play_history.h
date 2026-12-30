// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/device_database.h"

#include <QMap>
#include <QHash>
#include <memory>
#include <optional>

namespace iput::core {

struct PlayCounters {
    TrackPlays counter;
    quint64 plays = 0, skips = 0;
    qint64 seenAt = 0;
};

struct CountedPlays {
    quint64 plays = 0, skips = 0;
    quint32 newPlays = 0, newSkips = 0;
    bool record = false, isStart = false;
};
enum class PlayObservationMode { Count, RestoreBaseline };
CountedPlays countPlays(const std::optional<PlayCounters> &previous, const TrackPlays &observed,
                        PlayObservationMode mode = PlayObservationMode::Count);
// Only for interrupted sync rollback: unchanged counts may already be folded into iTunesDB.
bool shouldObserveBeforeRollback(const QString &devicePlayCounts, const QString &backupPlayCounts);

struct PlaySongKey {
    QString kind, key;
    qint64 durationMs = 0, song = 0;
};
// kind -> normalized key -> duration -> song. Library keys have duration 0.
using PlaySongIndex = QHash<QString, QHash<QString, QMap<qint64, qint64>>>;
bool rememberPlayKey(PlaySongIndex &index, const PlaySongKey &key);
QString playTagsKey(const TrackTags &tags);
qint64 resolvePlaySong(qint64 deviceSong, const QStringList &libraryIds, const TrackTags &tags,
                       qint64 durationMs, const PlaySongIndex &keys);

struct PlayStats {
    quint64 plays = 0, skips = 0;
    qint64 lastPlayed = 0, lastSkipped = 0, added = 0;
};
struct PlaySnapshotData;
class PlaySnapshot {
public:
    PlaySnapshot();
    PlayStats libraryPlays(const QString &libraryId, const TrackTags &tags,
                           qint64 durationMs) const;
    PlayStats devicePlays(const QString &guid, quint64 dbid,
                          const QStringList &libraryIds = {}) const;

private:
    friend class PlayHistory;
    explicit PlaySnapshot(std::shared_ptr<const PlaySnapshotData> data);
    std::shared_ptr<const PlaySnapshotData> m_data;
};

// Construct and use in a worker. The path is Paths::data + "/plays.db".
class PlayHistory {
public:
    explicit PlayHistory(QString path);
    const QString &path() const { return m_path; }
    bool hasDevice(const QString &guid) const;
    bool observe(const QString &guid, const QList<DatabaseTrack> &tracks,
                 const QMap<quint64, QStringList> &libraryIds, qint64 seenAt,
                 QString *error = nullptr, bool *changed = nullptr,
                 PlayObservationMode mode = PlayObservationMode::Count) const;
    bool linkLibraryIds(const QString &guid, const QMap<quint64, QStringList> &libraryIds,
                        QString *error = nullptr, bool *changed = nullptr) const;
    bool migrateLibraryIds(const QMap<QString, QString> &editedIds, QString *error = nullptr,
                           bool *changed = nullptr) const;
    std::optional<PlaySnapshot> snapshot(QString *error = nullptr) const;

private:
    QString m_path;
};

} // namespace iput::core
