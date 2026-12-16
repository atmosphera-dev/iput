// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "library/m3u8.h"
#include "media/tag_writer.h"

#include <functional>

namespace iput::core {

enum class LibraryKind { Music = 1, Movie = 2, MusicVideo = 32 };

struct LibraryFolder {
    QString path;
    LibraryKind videoKind = LibraryKind::MusicVideo;
    bool available = false;
};

struct LibraryItem {
    QString id;
    QString path;
    QByteArray contentHash;
    LibraryKind kind = LibraryKind::Music;
    TrackTags tags;
    qint64 durationMs = 0;
    qint64 sizeBytes = 0;
    bool available = false;
    QString folder;
};

struct LibraryPlaylist {
    QString path;
    PlaylistReadResult content;
    bool available = false;
    QString folder;
};

struct LibraryReaders {
    std::function<ProbeResult(const QString &)> probe;
    std::function<std::optional<ReadTagsResult>(const QString &, Container)> tags;
};

struct LibrarySnapshot {
    QList<LibraryFolder> folders;
    QList<LibraryItem> items;
    QList<LibraryPlaylist> playlists;
};

QString libraryItemId(const QByteArray &contentHash, const QString &absolutePath);
std::optional<LibraryKind> libraryKindFor(const ProbeResult &probe, LibraryKind videoKind);

class LibraryIndex {
public:
    explicit LibraryIndex(const QString &dbPath, LibraryReaders readers = {});

    // True also for a successfully recorded offline folder; old items remain visible.
    bool scanFolder(const QString &path, LibraryKind videoKind, QString *error = nullptr) const;
    bool removeFolder(const QString &path, QString *error = nullptr) const;
    std::optional<LibraryItem> indexFile(const QString &folder, const QString &path,
                                         QString *error = nullptr) const;
    std::optional<QList<LibraryFolder>> folders(QString *error = nullptr) const;
    std::optional<QList<LibraryItem>> items(QString *error = nullptr) const;
    std::optional<QList<LibraryPlaylist>> playlists(QString *error = nullptr) const;
    std::optional<LibrarySnapshot> snapshot(QString *error = nullptr) const;

private:
    QString m_dbPath;
    LibraryReaders m_readers;
    bool m_requiresFfprobe;
};

} // namespace iput::core
