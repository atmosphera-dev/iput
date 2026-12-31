// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/item_outcome.h"

#include "device/device_database.h"
#include "library/library_index.h"
#include "media/cleanup.h"
#include "media/conversion_cache.h"
#include "media/converter.h"
#include "media/import_rules.h"
#include "model/sync_types.h"

#include <QUuid>
#include <QHash>
#include <system_error>

namespace iput::core {

struct StagingDevice {
    QString guid;
    QString model;
    QString serial;

    bool operator==(const StagingDevice &) const = default;
};

enum class StageAction { Copy, Convert, Reject };
StageAction decideStagingAction(const ProbeResult &probe, MediaKind kind);
QString conversionRecipeId(Framing framing, VideoEncoder encoder);
QString audioConversionRecipeId(MusicAudioFormat format);
// What a conversion makes of its source (framing and cropped picture), independent of the
// encoder. A staged copy made with another recipe is stale.
QString derivedRecipe(Framing framing, const std::optional<PictureArea> &picture);

struct DerivedRecipes {
    QString current; // Empty when the source is staged as-is.
    QString legacy;  // What versions that recorded no recipe made: no picture crop.
};

using CoverNormalizer = std::function<QByteArray(const QByteArray &, int, const QString &)>;
using FingerprintProgress = std::function<bool(qint64)>; // Cumulative bytes; false cancels.
using ScanFingerprint = std::function<QByteArray(int, qint64, const FingerprintProgress &)>;
QByteArray scanFingerprint(int fd, qint64 size, const FingerprintProgress &report);
// Waits until everything written to the filesystem of a directory is on the disk.
bool flushFilesystem(const QString &directory);
using FlushFilesystem = std::function<bool(const QString &directory)>;
using CopyDeviceMedia = std::function<HashedCopy(const OpenMediaGeneration &, const QString &target,
                                                 const ConsumeChunk &)>;

struct StageOptions {
    QString cacheDirectory;
    FramingPreference framing = FramingPreference::Fill;
    MusicAudioFormat audioFormat = MusicAudioFormat::AacM4a;
    ConvertOptions conversion;
    std::function<void(const QString &relativePath)> converting;
    ArtistAliases artistAliases;
    CoverNormalizer coverNormalizer = normalizeCoverArt;
    MediaProcess::DiagnosticSink reportDiagnostic;
    std::function<void()> conversionEnded;
    std::function<void(quint64, quint64)> fileProgress;
};

struct StagingMedia {
    LibraryReaders readers;
    std::function<bool(const QString &, const TrackTags &, const ArtworkIntent &)> write;
    std::function<std::optional<quint64>(const QString &, std::error_code &)> filesystemDevice;
    ScanFingerprint fingerprint = scanFingerprint;
    QString artworkCache;
    CopyDeviceMedia copy = copyAndHash;
    FlushFilesystem flush = flushFilesystem;
    int importRules = importRulesVersion;
};

// What the plan already knows about an iPod track; its copy must still match it.
struct DeviceTrackCheck {
    std::optional<MountedFileGeneration> generation;
    QByteArray fingerprint; // Empty when the track didn't have to be hashed.
    ReportReadBytes read;   // Called for each chunk read from the iPod.
};
struct ImportedCopy {
    QByteArray fingerprint; // Of the bytes copied to staging.
    // Set when the content itself can't be used, now or later.
    struct Refusal {
        QByteArray fingerprint;
        QString reason; // A key for importFailureReason().
        QString tool;   // The ffprobe that looked at it.
    };
    std::optional<Refusal> refusal;
    quint64 bytesRead = 0; // From the iPod, also when the import failed.
    qint64 readNsecs = 0;
    qint64 readAt = 0; // When reading from the iPod started, in seconds since 1970.
    // Staging can't be written, for another reason than a lack of space. No other track can be
    // imported either.
    bool stagingFailed = false;
    // What a staging scan would find out about the published file; empty when it isn't certain.
    QString generation;
    QByteArray inspection;
};
struct ImportedFile {
    QString path; // Relative to staging.
    ImportedCopy copy;
    MountedFileGeneration source; // The iPod track the copy was made from.
};
// An iPod track that was read and can't be used, because of its content.
struct RefusedTrack {
    MountedFileGeneration source;
    MediaKind kind;
    QByteArray fingerprint;
    QString reason; // A key for importFailureReason().
    QString tool;   // The ffprobe that looked at it.
};

struct ScanProgress {
    quint32 itemsDone = 0, itemsTotal = 0;
    QString currentItem;
    quint64 bytesRead = 0;
};
using ReportScan = std::function<bool(const ScanProgress &)>;
using NeedStagingFingerprint = std::function<bool(const QString &, qint64)>;

struct DeviceScanProgress {
    ScanProgress files;
    quint64 bytesDone = 0, bytesTotal = 0;
    quint64 bytesRead = 0; // Actual source reads, excluding cached fingerprints.
    qint64 readNsecs = 0;
};
using ReportDeviceScan = std::function<void(const DeviceScanProgress &)>;

struct DeviceCatalog {
    QString generation;
    QList<DatabaseTrack> tracks;
    QList<DatabasePlaylist> playlists;
    bool dirty = true;
    // A cache hit has no fresh observation. Zero totals from libgpod are an observation.
    std::optional<QMap<quint64, TrackPlays>> plays;
};

QString deviceCatalogGeneration(const QString &mount);

using TypedFolderMounts = QMap<QString, bool>;

struct StagingCoverage {
    UncertainStagingRegions uncertain;
    TypedFolderMounts observedMounts;
};

struct SavedLibraryTrack {
    QString absolutePath;
    QString libraryItemId; // Empty if publication succeeded but indexing failed (error explains).
};

struct StagedItemEdits {
    std::optional<QString> title, artist, album, albumArtist;
    std::optional<int> trackNumber, discNumber;
    QString coverPath;
};

void applyStagedItemEdits(TrackTags &tags, const StagedItemEdits &edits);

struct StagedItemChange {
    QString relativePath;
    QString oldArtist, artist;
};

struct StagedPlaylistDocument {
    QString id, name, revision;
    QStringList entries;
};

class StagingNameAllocator {
public:
    using Lister = std::function<std::optional<QStringList>(const QString &, bool recursive)>;
    explicit StagingNameAllocator(QString root, Lister lister = {});
    bool load();
    bool loadParent(const QString &relative);
    bool refresh(const QString &relative);
    bool occupied(const QString &relative, const QString &except = {}) const;
    QStringList filesIn(const QString &parent) const;
    void reservePending(const QString &relative);
    void finishPending(const QString &relative, bool published);
    void release(const QString &relative);

private:
    bool merge(const QString &parent, bool recursive);
    void remember(const QString &relative);
    QString m_root;
    Lister m_lister;
    QHash<QString, QSet<QString>> m_paths;
    QHash<QString, QSet<QString>> m_children;
    QSet<QString> m_pending, m_listedParents, m_unlistable;
    bool m_loaded = false;
};

// Call on a serialized worker. Undo tokens belong to this instance and expire at commit of sync.
class StagingFolder {
public:
    explicit StagingFolder(const QString &root, StagingMedia media = {});
    StagingFolder(const StagingFolder &) = delete;
    StagingFolder &operator=(const StagingFolder &) = delete;

    bool initialize(const StagingDevice &device, QString *error = nullptr) const;
    std::optional<StagingDevice> readDevice(QString *error = nullptr) const;
    std::optional<LastSyncRecord> readLastSync(QString *error = nullptr) const;
    bool writeLastSync(const LastSyncRecord &record, QString *error = nullptr,
                       const TypedFolderMounts &observedMounts = {});
    std::optional<TypedFolderMounts> readLastSyncMounts(QString *error = nullptr) const;
    bool replaceLastSync(const LastSyncRecord &record, const TypedFolderMounts &mounts,
                         QString *error = nullptr);
    std::optional<StagingSnapshot>
    scan(QString *error = nullptr, const ReportScan &progress = {},
         ItemOutcomes *outcomes = nullptr, StagingCoverage *coverage = nullptr,
         const MediaProcess &process = {}, const NeedStagingFingerprint &needsHash = {},
         const std::optional<QSet<QString>> &changedPaths = {}) const;
    bool fillFingerprints(StagingSnapshot &snapshot, const QStringList &paths,
                          const MediaProcess &process) const;
    std::optional<QHash<QString, QByteArray>>
    scanDeviceFingerprints(const QString &mount, const QStringList &paths,
                           const ReportDeviceScan &report, const MediaProcess &process) const;
    // Call before anything records these files (paths relative to staging). A record or a cached
    // hash that outlives its file after a power loss would look like an edit by the user.
    bool flushFiles(const QStringList &paths) const;
    // Whether the file at this path is still the very file that a scan described.
    bool isScannedFile(const QString &relativePath, const StagingItem &scanned) const;
    // Free bytes for one more file of this kind, or -1 if unknown. A typed folder can be on
    // another drive than the work directory.
    qint64 availableBytes(MediaKind kind) const;
    // Saves what the import learned, so the next scan and track check read none of these files.
    void rememberImports(const QList<ImportedFile> &files) const;
    // Refused tracks are not read again while the file, its kind, ffprobe and the import rules stay
    // the same. Tracks without a remembered refusal are left out of the result.
    void rememberRefusals(const QList<RefusedTrack> &tracks) const;
    QHash<quint64, RefusedTrack>
    knownRefusals(const QList<DatabaseTrack> &tracks,
                  const QHash<quint64, MountedFileGeneration> &sources) const;
    // Removes the work directories that a killed import left behind. Call only when no import into
    // this folder runs.
    void removeUnfinishedImports() const;
    std::optional<DeviceCatalog> readDeviceCatalog(const QString &mount) const;
    void saveDeviceCatalog(const QString &mount, const DeviceCatalog &catalog) const;
    void forgetDeviceCatalog() const;
    QString deviceTrackThumbnail(const QString &mount, const QString &path, MediaKind kind,
                                 const MediaProcess &process) const;
    std::optional<QList<LibraryPlaylist>>
    scanPlaylists(QString *error = nullptr, ItemOutcomes *outcomes = nullptr,
                  ItemOutcomes *entrySkips = nullptr, bool requireReadable = false,
                  UncertainStagingRegions *regions = nullptr,
                  const QSet<QString> &linkedPaths = {}) const;
    std::optional<QString> stagePlaylist(const QString &name, const QStringList &members,
                                         const QString &replace = {},
                                         QString *error = nullptr) const;
    bool containsItem(const QString &relativePath) const;
    std::optional<StagedPlaylistDocument> getPlaylist(const QString &id,
                                                      QString *error = nullptr) const;
    std::optional<QString> savePlaylist(const QString &id, const QString &revision,
                                        const QString &name, const QStringList &entries,
                                        QString *error = nullptr,
                                        const std::function<bool()> &beginPublication = {}) const;

    // Successful add/import returns the relative staging path.
    // A conversion reports its derivedRecipe; a copy reports an empty one.
    std::optional<QString> stageFromLibrary(const LibraryItem &item, const StageOptions &options,
                                            QString *error = nullptr,
                                            StagingNameAllocator *batch = nullptr,
                                            QString *recipe = nullptr) const;
    std::optional<DerivedRecipes> derivedRecipes(const LibraryItem &item,
                                                 const StageOptions &options,
                                                 QString *error = nullptr) const;
    // Converts the source again and swaps it in at the same path, keeping the staged tags and
    // artwork. Returns the new fingerprint; on any failure the staged copy is untouched.
    std::optional<QByteArray> reconvertStagedItem(const LibraryItem &item,
                                                  const QString &relativePath,
                                                  const QByteArray &fingerprint,
                                                  const StageOptions &options,
                                                  QString *error = nullptr) const;
    std::optional<StagedItemChange>
    cleanUpStagedItem(const QString &relativePath, const ArtistAliases &aliases,
                      const CoverNormalizer &normalizer = normalizeCoverArt,
                      QString *error = nullptr, StagingNameAllocator *batch = nullptr,
                      const MediaProcess &process = {}) const;
    std::optional<StagedItemChange>
    editStagedItem(const QString &relativePath, const StagedItemEdits &edits,
                   const CoverNormalizer &normalizer = normalizeCoverArt, QString *error = nullptr,
                   StagingNameAllocator *batch = nullptr, const MediaProcess &process = {}) const;
    std::optional<QUuid> unstage(const QString &relativePath, QString *error = nullptr,
                                 const QUuid &batch = {});
    // `restored` gets the files that are back, also when others could not be restored.
    bool undoUnstage(const QUuid &token, QString *error = nullptr, QStringList *restored = nullptr);
    struct UnstageUndo {
        QMap<QString, QString> tokensByPath;
        QString latestToken, latestTitle;
    };
    std::optional<UnstageUndo> unstageUndo(QString *error = nullptr) const;
    std::optional<SavedLibraryTrack> saveToLibrary(const QString &relativePath,
                                                   const QString &folder, const LibraryIndex &index,
                                                   QString *error = nullptr,
                                                   StagingNameAllocator *batch = nullptr,
                                                   const MediaProcess &process = {}) const;
    std::optional<QString> publishToLibrary(const QString &relativePath, const QString &folder,
                                            const LibraryIndex &index, QString *error = nullptr,
                                            StagingNameAllocator *batch = nullptr,
                                            const MediaProcess &process = {}) const;
    // Reads the source once, into a work copy inside staging that is inspected and published.
    std::optional<QString> importDeviceTrack(const QString &sourcePath, TrackTags tags,
                                             bool sourceIsBackup, QString *error = nullptr,
                                             StagingNameAllocator *batch = nullptr,
                                             const MediaProcess &process = {},
                                             QString *failureKind = nullptr,
                                             const DeviceTrackCheck &expected = {},
                                             ImportedCopy *imported = nullptr) const;

private:
    bool storeLastSync(const LastSyncRecord &record, const TypedFolderMounts &mounts,
                       bool replaceMounts, QString *error);
    std::optional<StagedItemChange> rewriteStagedItem(const QString &relativePath,
                                                      const ArtistAliases &aliases,
                                                      const StagedItemEdits *edits,
                                                      const CoverNormalizer &normalizer,
                                                      QString *error, StagingNameAllocator *batch,
                                                      const MediaProcess &process) const;
    QString m_root;
    StagingMedia m_media;
};

} // namespace iput::core
