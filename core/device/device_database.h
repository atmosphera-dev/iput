// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/sync_types.h"
#include "model/track_tags.h"

#include <functional>
#include <utility>

namespace iput::core {

enum class DatabaseMode { ReadOnly, ReadWrite, CreateNew };

struct TrackPlays {
    quint32 plays = 0, skips = 0;
    qint64 lastPlayed = 0, lastSkipped = 0, added = 0;
    int rating = 0;
    bool operator==(const TrackPlays &) const = default;
};

struct DatabaseTrack : DeviceTrack {
    quint64 dbid = 0;
    TrackTags tags;
    quint32 mediaType = 0; // Preserve the raw value for device content outside M2's write scope.
    qint64 durationMs = 0;
    qint64 sizeBytes = 0;
    bool hasArtwork = false;
    QString generation; // Current generation on the mounted device (planning only).
    TrackPlays plays;   // libgpod totals, including the separate Play Counts file.
};

struct DatabasePlaylist {
    quint64 id = 0;
    QString name;
    QList<quint64> trackIds;
    bool master = false;
    bool special = false; // Smart or podcasts; never owned by staging.
};

inline QString deviceName(const QList<DatabasePlaylist> &playlists) {
    for (const auto &playlist : playlists)
        if (playlist.master)
            return playlist.name;
    return {};
}

struct PlaylistChange {
    quint64 id = 0;
    QString error;
};

struct TrackInput {
    TrackTags tags;
    qint64 durationMs = 0;
    QString mediaFile;   // Required for add; empty on update keeps the existing media.
    QString artworkFile; // Empty on update keeps the existing art.
};

struct TrackChange {
    quint64 dbid = 0;
    QString retiredMediaPath; // Candidate only; never unlinked by the database.
    QString error;
};

struct MediaCopyJournal {
    QString publicationId;
    std::function<QString(const QString &, const QString &, const QByteArray &)> journalCopy;
    std::function<QString(const QString &)> publishedCopy;
    std::function<QString(const QString &)> rejectedPartial;
    // Returns errno on failure; empty selects the production no-replace publisher.
    std::function<int(const QString &, const QString &)> publish;
    std::function<void(quint64)> copiedBytes;
};

class DeviceDatabase {
public:
    virtual ~DeviceDatabase() = default;
    void setCopyJournal(MediaCopyJournal journal) { m_copyJournal = std::move(journal); }

    // Empty errors mean success; failures carry deviceFailureKey(), never diagnostics.
    // Writable open requires the probed GUID.
    virtual QString open(const QString &mountPoint, DatabaseMode mode = DatabaseMode::ReadOnly,
                         const QString &expectedGuid = {}) = 0;
    virtual QList<DatabaseTrack> tracks() const = 0;
    virtual QList<DatabasePlaylist> playlists() const = 0;
    virtual TrackChange addTrack(const TrackInput &input) = 0;
    virtual TrackChange updateTrack(quint64 dbid, const TrackInput &input) = 0;
    virtual TrackChange removeTrack(quint64 dbid) = 0;
    // id == 0 creates a new ordinary playlist. Nonzero addresses an existing ID.
    virtual PlaylistChange setPlaylist(quint64 id, const QString &name,
                                       const QList<quint64> &trackIds) = 0;
    virtual QString removePlaylist(quint64 id) = 0;
    virtual QString setDeviceName(const QString &name) = 0;
    // The caller creates the backup before any device changes, and verifies after write.
    // Delete retired media only after verification and only if no live row refers to it.
    virtual QString write() = 0;
    virtual void close() = 0;

protected:
    MediaCopyJournal m_copyJournal;
};

} // namespace iput::core
