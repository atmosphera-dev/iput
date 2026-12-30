// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "library/m3u8.h"
#include "library/library_policy.h"
#include "model/item_outcome.h"
#include "media/tag_writer.h"
#include "media/process_runner.h"

#include <functional>
#include <QSet>
#include <QStringList>

namespace iput::core {

std::optional<FolderKind> parseFolderKind(const QString &key);
QString folderKindKey(FolderKind kind);
QString folderKindLabel(FolderKind kind);

struct LibraryFolder {
    QString path;
    FolderKind kind = FolderKind::All;
    bool available = false;
    bool incomplete = false;
    uint issueCount = 0;
    QString scanPolicyKey;
    bool covered = false;
};

enum class SourceStatus { Available, Missing, Offline, Unreadable };
SourceStatus sourceStatusFor(const QString &path, bool rootOnline);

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
    bool unverified = false;
    SourceStatus sourceStatus = SourceStatus::Offline;
    qint64 addedAt = 0;
};

// Unix seconds. A known path or a move keeps its date; legacy zero dates
// use the file date once it becomes reachable.
qint64 libraryAddedAt(std::optional<qint64> previous, std::optional<qint64> moved, qint64 fileDate,
                      qint64 observedAt, bool firstScan);

struct LibraryPlaylist {
    QString path;
    PlaylistReadResult content;
    bool available = false;
    QString folder;
    bool unverified = false;
    SourceStatus sourceStatus = SourceStatus::Offline;
    QByteArray fingerprint;
};

struct LibraryReaders {
    std::function<ProbeResult(const QString &)> probe;
    std::function<std::optional<ReadTagsResult>(const QString &, Container)> tags;
    std::function<bool(const QString &, const QString &)> available;
    std::function<bool(QString *)> beginSnapshot;
    std::function<void()> afterEnumeration;
    std::function<void(const QString &)> beforeDiscovery;
};

ProbeResult readMediaProbe(const LibraryReaders &readers, const QString &path,
                           std::optional<MediaError> *error, const MediaProcess &media);

struct LibrarySnapshot {
    QList<LibraryFolder> folders;
    QList<LibraryItem> items;
    QList<LibraryPlaylist> playlists;
    ItemOutcomes outcomes;
    QSet<QString> unsupportedPaths;
    // Folders whose own last scan rejected a file that can now be converted.
    QStringList convertibleFolders;
};

QString libraryItemId(const QByteArray &contentHash, const QString &absolutePath);
std::optional<LibraryKind> libraryKindFor(const ProbeResult &probe, FolderKind kind);
bool folderAllowsLibraryKind(FolderKind folder, LibraryKind item);
bool unsupportedLibraryAudioSuffix(const QString &suffix);
bool libraryMusicSuffix(const QString &suffix);
QString libraryScanIssueReason(QStringView key);

struct LibraryScanProgress {
    enum class Activity { Read, List, Write };
    uint itemsDone = 0, itemsTotal = 0;
    QString currentItem;
    quint64 bytesDone = 0, bytesTotal = 0;
    Activity activity = Activity::Read;
};
// False stops the scan before publishing a partial index.
using LibraryScanReport = std::function<bool(const LibraryScanProgress &)>;
// Run a synchronous index mutation on its owning worker. The scan itself may
// inspect files elsewhere, without holding a database connection or writer lock.
using LibraryWrite = std::function<bool(const std::function<bool()> &)>;

class LibraryIndex {
public:
    explicit LibraryIndex(const QString &dbPath, LibraryReaders readers = {},
                          MediaProcess media = {}, bool readOnly = false,
                          const QStringList &excluded = {},
                          std::optional<LibraryFolderKinds> configured = {});

    // True also for a successfully recorded offline folder; matching old items remain visible.
    bool scanFolder(const QString &path, FolderKind kind, QString *error = nullptr,
                    const LibraryScanReport &report = {}, ItemOutcomes *outcomes = nullptr,
                    const QStringList &excluded = {}, const LibraryWrite &write = {}) const;
    bool prepare(QString *error = nullptr) const;
    std::optional<QStringList> changedFolders(QString *error = nullptr,
                                              const std::function<bool()> &cancelled = {},
                                              const QStringList &roots = {},
                                              QMap<QString, QStringList> *observed = nullptr) const;
    bool reconcileFolders(const QSet<QString> &desired, QString *error = nullptr) const;
    bool removeFolder(const QString &path, QString *error = nullptr) const;
    std::optional<LibraryItem> indexFile(const QString &folder, const QString &path,
                                         QString *error = nullptr) const;
    bool excludeItem(const LibraryItem &item, QString *error = nullptr) const;
    bool excludePlaylist(const LibraryPlaylist &playlist, QString *error = nullptr) const;
    std::optional<LibraryItem> restoreItem(const QString &path, QString *error = nullptr) const;
    // Reindex all verified occurrences of an edited path in one library write.
    std::optional<LibraryItem> reindexEditedFile(const LibraryItem &previous,
                                                 QString *error = nullptr) const;
    QMap<QString, QString> editedIds() const;
    std::optional<QList<LibraryFolder>> folders(QString *error = nullptr) const;
    std::optional<QList<LibraryItem>> items(QString *error = nullptr) const;
    std::optional<QList<LibraryPlaylist>> playlists(QString *error = nullptr) const;
    std::optional<LibrarySnapshot> snapshot(QString *error = nullptr) const;

private:
    std::optional<LibraryItem> indexFile(const QString &folder, const QString &path, QString *error,
                                         bool restore) const;
    QString m_dbPath;
    LibraryReaders m_readers;
    MediaProcess m_media;
    bool m_readOnly;
    LibraryPolicy m_policy;
    std::optional<LibraryFolderKinds> m_configured;
};

} // namespace iput::core
