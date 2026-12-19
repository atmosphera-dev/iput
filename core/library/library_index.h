// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "library/m3u8.h"
#include "model/item_outcome.h"
#include "media/tag_writer.h"
#include "media/process_runner.h"

#include <functional>
#include <QSet>

namespace iput::core {

enum class LibraryKind { Music = 1, Movie = 2, MusicVideo = 32 };
// Values 2 and 32 preserve the meaning of the existing SQLite video_kind column.
enum class FolderKind { Music = 1, Movies = 2, All = 32, MusicVideos = 33 };

std::optional<FolderKind> parseFolderKind(const QString &key);
QString folderKindKey(FolderKind kind);
QString folderKindLabel(FolderKind kind);

struct LibraryFolder {
    QString path;
    FolderKind kind = FolderKind::All;
    bool available = false;
    bool incomplete = false;
    uint issueCount = 0;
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
    std::function<bool(const QString &, const QString &)> available;
    std::function<bool(QString *)> beginSnapshot;
};

ProbeResult readMediaProbe(const LibraryReaders &readers, const QString &path, QString *error,
                           const MediaProcess &media);

struct LibrarySnapshot {
    QList<LibraryFolder> folders;
    QList<LibraryItem> items;
    QList<LibraryPlaylist> playlists;
    ItemOutcomes outcomes;
    QSet<QString> unsupportedPaths;
};

QString libraryItemId(const QByteArray &contentHash, const QString &absolutePath);
std::optional<LibraryKind> libraryKindFor(const ProbeResult &probe, FolderKind kind);
bool unsupportedLibraryAudioSuffix(const QString &suffix);

struct LibraryScanProgress {
    uint itemsDone = 0, itemsTotal = 0;
    QString currentItem;
};
// False stops the scan before publishing a partial index.
using LibraryScanReport = std::function<bool(const LibraryScanProgress &)>;

class LibraryIndex {
public:
    explicit LibraryIndex(const QString &dbPath, LibraryReaders readers = {},
                          MediaProcess media = {});

    // True also for a successfully recorded offline folder; old items remain visible.
    bool scanFolder(const QString &path, FolderKind kind, QString *error = nullptr,
                    const LibraryScanReport &report = {}, ItemOutcomes *outcomes = nullptr) const;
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
    MediaProcess m_media;
};

} // namespace iput::core
