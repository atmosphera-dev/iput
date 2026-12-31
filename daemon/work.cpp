// SPDX-License-Identifier: GPL-3.0-or-later
#include "work.h"
#include "connect-timing.h"
#include "files/media_generation.h"
#include "files/trash.h"
#include "history/play_history.h"
#include "io/one-pass-io.h"
#include "media-work-gate.h"
#include "progress-mailbox.h"
#include "presentation.h"
#include "sync.h"
#include "backup/backup.h"
#include "device/gpod_database.h"
#include "device/scsi_sysinfo.h"
#include "device/verify_device.h"
#include "media/artwork.h"
#include "media/conversion_cache.h"
#include "media/primary_stream.h"
#include "media/probe_cache.h"
#include "planner/planner.h"
#include "staging/media_kind.h"
#include "staging/staging_path.h"

#include <QDateTime>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <utility>
#include <fcntl.h>
#include <unistd.h>

namespace iput::daemon {
using namespace Qt::StringLiterals;
using namespace core;
namespace {

MediaProcess deviceMedia(const std::atomic_bool &cancel, const QString &operation,
                         const QString &id = {}) {
    return {&cancel, nullptr, mediaDiagnostics(operation, id)};
}
Result failed(QString text) {
    if (const auto failure = deviceFailureFromKey(text.section(u';', 0, 0)))
        return deviceFailureResult(text, *failure);
    return {u"Failed"_s, std::move(text)};
}

quint64 treeBytes(const QString &path, const ReportBackup &report = {}) {
    quint64 bytes = 0;
    BackupProgress progress{u"list"_s};
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        bytes += quint64(it.fileInfo().size());
        ++progress.itemsDone;
        if (report) {
            progress.currentItem = it.fileName();
            report(progress);
        }
    }
    return bytes;
}

Rows listBackups(const QString &root) {
    Rows result;
    for (const auto &info : QDir(root).entryInfoList(
             QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name | QDir::Reversed)) {
        const auto id = info.fileName();
        const auto scope = backupScope(info.filePath());
        if (!validBackupId(id) || !scope)
            continue;
        const auto created = info.lastModified().toSecsSinceEpoch();
        const auto initial = id.endsWith(u"-initial"_s);
        const auto bytes = treeBytes(info.filePath());
        result.append({{u"id"_s, id},
                       {u"created"_s, created},
                       {u"initial"_s, initial},
                       {u"scope"_s, backupScopeName(*scope)},
                       {u"bytes"_s, bytes},
                       {u"text"_s, backupText(id, created, initial, bytes)}});
    }
    return result;
}

QString trackThumbnail(const Paths &paths, const QString &file, MediaKind kind,
                       const QByteArray &embedded, const MediaProcess &process = {}) {
    return cacheArtworkThumbnail(
        QDir(paths.cache).filePath(u"artwork"_s),
        readArtworkCover(file, kind, embedded, process, QDir(paths.cache).filePath(u"artwork"_s)),
        process, file);
}

} // namespace

QString sourceStatusKey(SourceStatus status) {
    switch (status) {
    case SourceStatus::Available:
        return u"available"_s;
    case SourceStatus::Missing:
        return u"missing"_s;
    case SourceStatus::Offline:
        return u"offline"_s;
    case SourceStatus::Unreadable:
        return u"unreadable"_s;
    }
    return {};
}

void setLibrarySource(QVariantMap &row, SourceStatus status, bool unverified) {
    const auto key = sourceStatusKey(status);
    row.insert(u"sourceStatus"_s, key);
    row.insert(u"state"_s, unverified                          ? u"unverified"_s
                           : status == SourceStatus::Available ? u"none"_s
                                                               : key);
    row.insert(u"reason"_s, unverified                           ? u"Updating library"_s
                            : status == SourceStatus::Missing    ? u"Library file is missing"_s
                            : status == SourceStatus::Offline    ? u"Library folder is offline"_s
                            : status == SourceStatus::Unreadable ? u"Library file cannot be read"_s
                                                                 : QString{});
}

Rows playlistRows(const QList<LibraryPlaylist> &lists, const QMap<QString, QVariantMap> &tracks,
                  const QDir &root, bool library) {
    Rows rows;
    for (const auto &list : lists) {
        QStringList ids, stageMembers;
        quint64 size = 0, duration = 0;
        uint skipped = 0;
        for (const auto &entry : list.content.entries) {
            const auto row = tracks.value(QDir::cleanPath(entry.localPath));
            if (row.isEmpty()) {
                ++skipped;
                continue;
            }
            ids.append(row.value(u"id"_s).toString());
            if (row.value(u"available"_s, true).toBool())
                stageMembers.append(ids.last());
            size += row.value(u"sizeBytes"_s).toULongLong();
            duration += row.value(u"durationMs"_s).toULongLong();
            if (!row.value(u"stageEligible"_s, true).toBool())
                ++skipped;
        }
        QVariantMap row{{u"id"_s, library ? list.path : root.relativeFilePath(list.path)},
                        {u"kind"_s, u"playlist"_s},
                        {u"title"_s, QFileInfo(list.path).completeBaseName()},
                        {u"count"_s, uint(ids.size())},
                        {u"itemIds"_s, ids},
                        {u"sizeBytes"_s, size},
                        {u"durationMs"_s, duration},
                        {u"state"_s, list.available ? u"none"_s : u"offline"_s}};
        if (library) {
            row.insert(u"available"_s, list.available);
            row.insert(u"canRemove"_s, true);
            row.insert(u"memberIds"_s, QStringList{list.path});
            if (list.available)
                row.insert(u"stageMembers"_s, stageMembers);
            row.insert(u"folder"_s, list.folder);
            row.insert(u"path"_s, list.path);
            row.insert(u"fileSizeBytes"_s, quint64(qMax<qint64>(0, QFileInfo(list.path).size())));
            setLibrarySource(row, list.sourceStatus, list.unverified);
        } else {
            row.insert(u"skippedCount"_s, skipped);
        }
        rows.append(row);
    }
    return rows;
}

namespace {
const QStringList restoreStateKeys{u"PlaylistIds"_s, u"SyncedPlaylists"_s, u"LastSync"_s};

std::optional<QJsonObject> trustedPendingRestore(const QJsonObject &state) {
    const auto pending = state.value(u"PendingRestore"_s);
    if (stateRecovered(state) || pending.isUndefined())
        return std::nullopt;
    return pending.toObject();
}

bool verifiedRestorePending(const QJsonObject &state) {
    const auto pending = trustedPendingRestore(state);
    return pending && pending->value(u"verified"_s).toBool();
}

bool trustedRestoreRequired(const QJsonObject &state) {
    return trustedPendingRestore(state).has_value() ||
           (!stateRecovered(state) && state.contains(u"PendingPublication"_s));
}

void clearRecoveredJournals(QJsonObject &state) {
    clearStateRecovery(state);
    for (const auto &key : {u"PendingPublication"_s, u"PendingRestore"_s, u"Retired"_s})
        state.remove(key);
}

PlaylistIds playlistIds(const QJsonObject &state) {
    PlaylistIds ids;
    const auto saved = state.value(u"PlaylistIds"_s).toObject();
    QSet<quint64> seen;
    for (auto it = saved.begin(); it != saved.end(); ++it) {
        const auto id = it.value().toString().toULongLong();
        if (id && isStagingPlaylistPath(it.key()) && !seen.contains(id)) {
            seen.insert(id);
            ids.insert(it.key(), id);
        }
    }
    return ids;
}

QJsonObject savePlaylistIds(QJsonObject state, const PlaylistIds &ids) {
    QJsonObject rows;
    for (auto it = ids.cbegin(); it != ids.cend(); ++it)
        rows.insert(it.key(), QString::number(it.value()));
    state.insert(u"PlaylistIds"_s, rows);
    return state;
}

uint summaryRemovals(uint trackRemovals, const PlaylistIds &ids, const StagedPlaylists &staged,
                     const QSet<QString> &uncertainPlaylists, bool hasPlan,
                     const QMap<quint64, DatabasePlaylist> &deviceLists) {
    uint count = trackRemovals;
    for (auto it = ids.cbegin(); it != ids.cend(); ++it) {
        if (staged.contains(it.key()) || uncertainPlaylists.contains(it.key()))
            continue;
        const auto list = deviceLists.value(it.value());
        if (!hasPlan || (list.id && !list.master && !list.special))
            ++count;
    }
    return count;
}

// The recipe names the conversion that made a derived copy; copies as-is have none.
QJsonObject stagingLink(const QString &path, const QByteArray &fingerprint,
                        const QString &recipe = {}) {
    QJsonObject link{{u"path"_s, path},
                     {u"fingerprint"_s, QString::fromLatin1(fingerprint.toHex())}};
    if (!recipe.isEmpty())
        link.insert(u"recipe"_s, recipe);
    return link;
}

Result rememberLibraryLink(Settings &settings, const QString &root, const QString &id,
                           const QString &path, bool savedToLibrary = false,
                           const QString &recipe = {}, const QString &artworkGeneration = {}) {
    const auto fingerprint = sha256File(QDir(root).filePath(path));
    if (fingerprint.isEmpty())
        return failed(u"Cannot fingerprint staged item: "_s + path);
    auto state = settings.value;
    auto links = state.value(u"LibraryLinks"_s).toObject();
    auto link = stagingLink(path, fingerprint, recipe);
    if (!artworkGeneration.isEmpty())
        link.insert(u"artworkGeneration"_s, artworkGeneration);
    links.insert(id, link);
    state.insert(u"LibraryLinks"_s, links);
    if (savedToLibrary) {
        auto imported = state.value(u"Imported"_s).toArray();
        for (auto i = imported.size(); i > 0; --i) {
            if (imported.at(i - 1).toString() == path)
                imported.removeAt(i - 1);
        }
        state.insert(u"Imported"_s, imported);
    }
    return settings.save(state);
}

Result migrateEditedLibraryLinks(Settings &settings, const LibraryIndex &index, const Paths &paths,
                                 WorkResult &out) {
    const auto remaps = index.editedIds();
    const PlayHistory history(QDir(paths.data).filePath(u"plays.db"_s));
    if (!remaps.isEmpty() && QFileInfo::exists(history.path())) {
        QString error;
        bool changed = false;
        if (!history.migrateLibraryIds(remaps, &error, &changed))
            qWarning().noquote() << "Play history:" << error;
        else
            out.playsChanged |= changed;
    }
    auto links = settings.value.value(u"LibraryLinks"_s).toObject();
    if (links.isEmpty())
        return {};
    bool changed = false;
    for (auto it = remaps.cbegin(); it != remaps.cend(); ++it) {
        const auto old = links.take(it.key());
        if (old.isUndefined())
            continue;
        if (!links.contains(it.value()))
            links.insert(it.value(), old);
        changed = true;
    }
    if (!changed)
        return {};
    auto state = settings.value;
    state.insert(u"LibraryLinks"_s, links);
    return settings.save(state);
}

QMap<QString, QByteArray> rewriteFingerprints(const Settings &settings, const QDir &root,
                                              const QString &relative) {
    QMap<QString, QByteArray> hashes;
    hashes.insert(relative, sha256File(root.filePath(relative)));
    const auto links = settings.value.value(u"LibraryLinks"_s).toObject();
    for (auto it = links.begin(); it != links.end(); ++it) {
        const auto path = it.value().toObject().value(u"path"_s).toString();
        if (isStagingPlaylistPath(path) && !hashes.contains(path))
            hashes.insert(path, sha256File(root.filePath(path)));
    }
    return hashes;
}

Result migrateRewriteState(Settings &settings, const QDir &root, const QString &oldPath,
                           const QString &newPath, const QMap<QString, QByteArray> &previous) {
    auto state = settings.value;
    auto links = state.value(u"LibraryLinks"_s).toObject();
    const auto before = links;
    for (auto it = before.begin(); it != before.end(); ++it) {
        const auto link = it.value().toObject();
        const auto path = link.value(u"path"_s).toString();
        if (linkedStagingPath(link, previous.value(path)).isEmpty())
            continue;
        const auto target = path == oldPath ? newPath : path;
        const auto hash = sha256File(root.filePath(target));
        if (hash.isEmpty())
            return failed(u"Cannot fingerprint edited staging item: "_s + target);
        // Keep source-art identity and recipe when staged tags or artwork are edited.
        auto updated = link;
        updated.insert(u"path"_s, target);
        updated.insert(u"fingerprint"_s, QString::fromLatin1(hash.toHex()));
        links.insert(it.key(), updated);
    }
    state.insert(u"LibraryLinks"_s, links);
    auto imported = state.value(u"Imported"_s).toArray();
    for (qsizetype i = 0; i < imported.size(); ++i) {
        if (imported.at(i).toString() == oldPath)
            imported.replace(i, newPath);
    }
    state.insert(u"Imported"_s, imported);
    return state == settings.value ? Result{} : settings.save(state);
}

QJsonArray orderedTrackIds(const QList<quint64> &tracks) {
    QJsonArray result;
    for (const auto id : tracks)
        result.append(QString::number(id));
    return result;
}

QMap<QString, QStringList> reverseStagingLinks(const QJsonObject &state) {
    QMap<QString, QStringList> result;
    const auto links = state.value(u"LibraryLinks"_s).toObject();
    for (auto it = links.begin(); it != links.end(); ++it)
        result[it.value().toObject().value(u"path"_s).toString()].append(it.key());
    return result;
}

QStringList verifiedLinks(const QStringList &ids, const QJsonObject &links,
                          const QByteArray &fingerprint) {
    QStringList result;
    for (const auto &id : ids) {
        if (!linkedStagingPath(links.value(id).toObject(), fingerprint).isEmpty())
            result.append(id);
    }
    return result;
}

std::optional<QString> eligibleSaveOrigin(const LibrarySnapshot &snapshot,
                                          const QStringList &links) {
    std::optional<QString> result;
    for (const auto &item : snapshot.items) {
        if (!item.available || !links.contains(item.id))
            continue;
        const OpenMediaGeneration original(item.path);
        if (item.contentHash.isEmpty() ||
            sha256File(original.descriptorPath()) != item.contentHash || !original.unchanged())
            continue;
        if (result && *result != item.id)
            return std::nullopt;
        result = item.id;
    }
    return result;
}

QJsonArray strings(const QSet<QString> &values) {
    QJsonArray array;
    auto list = values.values();
    list.sort();
    for (const auto &value : list)
        array.append(value);
    return array;
}

QSet<QString> stringSet(const QJsonValue &value) {
    QSet<QString> result;
    for (const auto &entry : value.toArray())
        result.insert(entry.toString());
    return result;
}

bool supported(const DatabaseTrack &track) {
    return track.mediaType == quint32(MediaKind::Music) ||
           track.mediaType == quint32(MediaKind::MusicVideo);
}

QString retiredRelative(const QString &mount, const QString &path) {
    static const QRegularExpression media(u"\\AiPod_Control/Music/F[0-9]+/[^/]+\\z"_s,
                                          QRegularExpression::CaseInsensitiveOption);
    const auto relative = QDir(mount).relativeFilePath(path);
    return !path.isEmpty() && media.match(relative).hasMatch() && !relative.endsWith(u"/."_s) &&
                   !relative.endsWith(u"/.."_s)
               ? relative
               : QString();
}
} // namespace

QVariantMap trackRow(const QString &id, const TrackTags &tags, quint64 bytes, quint64 duration,
                     const QString &artwork) {
    return {{u"id"_s, id},
            {u"kind"_s, tags.kind == MediaKind::MusicVideo ? u"music-video"_s : u"song"_s},
            {u"title"_s, tags.title},
            {u"artist"_s, tags.artist()},
            {u"album"_s, tags.album},
            {u"albumArtist"_s, tags.albumArtist()},
            {u"trackNumber"_s, uint(std::max(0, tags.trackNumber))},
            {u"discNumber"_s, uint(std::max(0, tags.discNumber))},
            {u"durationMs"_s, duration},
            {u"sizeBytes"_s, bytes},
            {u"state"_s, u"none"_s},
            {u"artwork"_s, artwork}};
}

namespace {

TagPatch libraryCleanupPatch(const LibraryItem &item, const ArtistAliases &aliases) {
    const auto proposal = cleanTrackTags({item.tags, QFileInfo(item.path).fileName(), aliases, {}},
                                         CleanupSurface::Library);
    const auto &tags = proposal.tags;
    TagPatch patch;
    if (tags.title != item.tags.title)
        patch.title = tags.title;
    if (tags.album != item.tags.album)
        patch.album = tags.album;
    if (tags.genre != item.tags.genre)
        patch.genre = tags.genre;
    if (tags.artists != item.tags.artists)
        patch.artists = tags.artists;
    if (tags.albumArtists != item.tags.albumArtists)
        patch.albumArtists = tags.albumArtists;
    if (tags.trackNumber != item.tags.trackNumber)
        patch.trackNumber = tags.trackNumber;
    return patch;
}

bool hasTagPatch(const TagPatch &patch) {
    return patch.title || patch.album || patch.genre || patch.artists || patch.albumArtists ||
           patch.trackNumber || patch.discNumber || patch.artwork.mode != ArtworkIntent::Preserve;
}

bool libraryCanPatch(const LibraryItem &item) {
    return item.available && patchableTagContainer(item.path) != Container::Unknown &&
           QFileInfo(item.path).isWritable();
}

struct LibraryFixAssessment {
    TagPatch patch;
    bool missingCover = false;
};

LibraryFixAssessment assessLibraryFix(const LibraryItem &item, const ArtistAliases &aliases,
                                      const MediaProcess &process, const QString &artworkCache,
                                      bool deferArtwork) {
    LibraryFixAssessment result{libraryCleanupPatch(item, aliases)};
    if (!item.available || item.kind == LibraryKind::Movie)
        return result;
    const auto metadata = readTags(item.path);
    if (!metadata || (coverFormat(metadata->cover) != CoverFormat::Unknown &&
                      !isDummyCoverHash(metadata->cover)))
        return result;
    result.missingCover = true;
    if (!libraryCanPatch(item))
        return result;
    const auto kind =
        item.kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
    const auto cover =
        readArtworkCover(item.path, kind, {}, process, artworkCache, nullptr, deferArtwork);
    if (!cover.isEmpty())
        result.patch.artwork = {ArtworkIntent::Replace, cover};
    return result;
}

void setLibraryTagCapabilities(QVariantMap &row, const LibraryItem &item,
                               const ArtistAliases &aliases, const MediaProcess &process,
                               const QString &artworkCache, bool deferArtwork = true) {
    const auto editable = libraryCanPatch(item);
    const auto assessment = assessLibraryFix(item, aliases, process, artworkCache, deferArtwork);
    row.insert(u"canEdit"_s, editable);
    row.insert(u"canFix"_s, editable);
    // Counts and execution use the same actual patch. A coverless song with no
    // sidecar is still missing information, but Fix cannot change that alone.
    row.insert(u"needsFix"_s, editable && hasTagPatch(assessment.patch));
    row.insert(u"needsInfo"_s, assessment.missingCover);
    row.insert(u"needsInfoReason"_s, assessment.missingCover ? u"Missing cover art"_s : QString{});
    row.insert(u"needsInfoLabel"_s,
               assessment.missingCover ? needsInfoLabel({InfoIssue::Cover}) : QString{});
    row.insert(u"artists"_s, item.tags.artists);
    row.insert(u"albumArtists"_s, item.tags.albumArtists);
}

std::optional<TagPatch> parseLibraryTagPatch(const QVariantMap &fields) {
    TagPatch patch;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const auto &key = it.key();
        const auto type = it.value().metaType().id();
        if (type == QMetaType::QString && (key == u"title"_s || key == u"album"_s)) {
            const auto value = it.value().toString();
            if (value.contains(u'\0'))
                return std::nullopt;
            (key == u"title"_s ? patch.title : patch.album) = value;
        } else if (type == QMetaType::QStringList &&
                   (key == u"artist"_s || key == u"albumArtist"_s)) {
            const auto values = it.value().toStringList();
            if (std::any_of(values.cbegin(), values.cend(),
                            [](const auto &v) { return v.isEmpty() || v.contains(u'\0'); }))
                return std::nullopt;
            (key == u"artist"_s ? patch.artists : patch.albumArtists) = values;
        } else if (type == QMetaType::UInt && (key == u"trackNumber"_s || key == u"discNumber"_s)) {
            const auto value = it.value().toUInt();
            if (value > 32767)
                return std::nullopt;
            (key == u"trackNumber"_s ? patch.trackNumber : patch.discNumber) = int(value);
        } else if (type == QMetaType::QString && key == u"coverPath"_s) {
            const auto path = it.value().toString();
            if (!absolutePath(path))
                return std::nullopt;
            QFile file(path);
            if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
                return std::nullopt;
            const auto bytes = file.read(16 * 1024 * 1024 + 1);
            if (coverFormat(bytes) == CoverFormat::Unknown)
                return std::nullopt;
            patch.artwork = {ArtworkIntent::Replace, bytes};
        } else {
            return std::nullopt;
        }
    }
    return hasTagPatch(patch) ? std::optional(patch) : std::nullopt;
}

} // namespace

QVariantMap libraryTrackRow(const LibraryItem &item, const QString &artwork,
                            const MediaProcess &process) {
    auto tags = item.tags;
    tags.kind = item.kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
    auto row = trackRow(item.id, tags, quint64(item.sizeBytes), quint64(item.durationMs), artwork);
    row.insert(u"available"_s, item.available);
    row.insert(u"canRemove"_s, true);
    row.insert(u"canTrash"_s, item.available);
    setLibrarySource(row, item.sourceStatus, item.unverified);
    row.insert(u"folder"_s, item.folder);
    row.insert(u"added"_s, item.addedAt);
    row.insert(u"path"_s, item.path);
    if (item.available && item.kind != LibraryKind::Movie)
        setPreviewMedia(row, item.path, {}, process);
    return row;
}

WorkResult runLibraryMetadataAction(const Paths &paths, const QJsonObject &settings,
                                    const LibraryReaders &readers, const QStringList &staging,
                                    const LibraryMetadataRequest &request,
                                    const std::atomic_bool &cancel, const Report &report) {
    WorkResult out;
    const bool edit = !request.editId.isEmpty();
    const auto patch = edit ? parseLibraryTagPatch(request.fields) : std::nullopt;
    if (edit && !patch) {
        out.result = {u"InvalidArgument"_s, u"Invalid library edit fields or artwork"_s};
        return out;
    }
    const LibraryIndex index(paths.library(), readers, deviceMedia(cancel, u"Library metadata"_s),
                             false, staging, configuredLibraryFolders(settings));
    QString error;
    const auto snapshot = index.snapshot(&error);
    if (!snapshot) {
        qWarning().noquote() << "Library metadata:" << error;
        out.result = failed(userReason(MediaFailure::Io, MediaOperation::Inspect));
        return out;
    }
    Progress progress{.phase = edit ? BackgroundPhase::SaveChanges : BackgroundPhase::FixMetadata};
    report(progress);
    const auto aliases = artistAliases(settings);
    const auto process = deviceMedia(cancel, u"Library metadata"_s);
    const auto artworkCache = QDir(paths.cache).filePath(u"artwork"_s);
    QStringList ids{request.editId};
    if (!edit) {
        Rows tracks;
        QMap<QString, QVariantMap> byPath;
        for (const auto &item : snapshot->items) {
            if (item.kind == LibraryKind::Movie)
                continue;
            auto tags = item.tags;
            tags.kind =
                item.kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
            auto row = trackRow(item.id, tags, item.sizeBytes, item.durationMs);
            row.insert(u"folder"_s, item.folder);
            row.insert(u"path"_s, item.path);
            row.insert(u"available"_s, item.available);
            setLibraryTagCapabilities(row, item, aliases, process, artworkCache, false);
            tracks.append(row);
            byPath.insert(item.path, row);
        }
        // A folder's Fix covers the tracks inside it, not tracks its playlists name elsewhere.
        const auto requested = expandLibraryDirectories(*snapshot, request.ids, false);
        const bool emptyFolders =
            request.scope == u"items"_s && !request.ids.isEmpty() && requested.isEmpty();
        const auto selected =
            emptyFolders
                ? std::optional(QStringList{})
                : libraryFixSelection(
                      tracks, playlistRows(snapshot->playlists, byPath, QDir(), true),
                      libraryFolderRows(*snapshot), request.scope, requested, request.context);
        if (!selected) {
            out.result = {u"InvalidArgument"_s, u"Invalid library metadata scope"_s};
            return out;
        }
        ids = *selected;
    }
    ItemOutcomes failures;
    bool refresh = false;
    uint successful = 0;
    progress.total = uint(ids.size());
    QString resultCode = u"LibraryFileSkipped"_s;
    for (const auto &id : ids) {
        if (cancel.load())
            break;
        const auto item = std::find_if(snapshot->items.cbegin(), snapshot->items.cend(),
                                       [&](const auto &row) { return row.id == id; });
        if (item == snapshot->items.cend()) {
            failures.skip(id, {}, {}, u"Library item not found"_s);
            resultCode = u"NotFound"_s;
            continue;
        }
        auto failure =
            !item->available
                ? std::optional(MediaError{MediaFailure::Unreadable, {}})
                : patchMediaTags(
                      item->path, item->contentHash,
                      edit ? *patch
                           : assessLibraryFix(*item, aliases, process, artworkCache, false).patch,
                      [&] { return !cancel.load(); });
        if (!failure) {
            refresh = true;
            error.clear();
            if (!index.reindexEditedFile(*item, &error))
                failure = MediaError{MediaFailure::Io, error};
        }
        if (failure) {
            if (!failure->diagnostic.isEmpty())
                qWarning().noquote() << "Library metadata:" << failure->diagnostic;
            if (failure->kind == MediaFailure::MetadataNotPreservable)
                resultCode = u"MetadataNotPreservable"_s;
            failures.skip(id, failure->recoveryPath.isEmpty() ? item->path : failure->recoveryPath,
                          item->tags.title, userReason(failure->kind, MediaOperation::Inspect), {},
                          mediaFailureKey(failure->kind));
        } else {
            ++successful;
        }
        progress.current = item->tags.title;
        ++progress.done;
        report(progress);
    }
    if (refresh) {
        const std::atomic_bool finish{false};
        out = refreshLibrary(paths, settings, false, finish, {}, {}, readers, staging);
        out.pendingLibraryScans.clear();
        out.libraryLinksChanged = successful != 0;
    }
    if (out.result.ok())
        out.result = cancel.load() ? cancelled()
                                   : outcomeResult(failures, resultCode, successful,
                                                   OutcomeDetailDestination::Message);
    out.processedCount = successful;
    return out;
}

namespace {

struct LibraryTrashEntry {
    QString path, canonical, folder, trash;
    QByteArray hash;
    // A directory entry records its identity and the indexed files it held, instead of a hash.
    bool directory = false;
    QByteArray identity;
    QStringList files;
};

QJsonObject trashEntryJson(const LibraryTrashEntry &entry) {
    QJsonObject json{{u"path"_s, entry.path},
                     {u"canonical"_s, entry.canonical},
                     {u"folder"_s, entry.folder},
                     {u"trash"_s, entry.trash}};
    if (entry.directory) {
        json.insert(u"kind"_s, u"directory"_s);
        json.insert(u"identity"_s, QString::fromLatin1(entry.identity));
        json.insert(u"files"_s, QJsonArray::fromStringList(entry.files));
    } else {
        json.insert(u"hash"_s, QString::fromLatin1(entry.hash.toHex()));
    }
    return json;
}

LibraryTrashEntry readTrashEntry(const QJsonObject &entry) {
    LibraryTrashEntry result{
        entry.value(u"path"_s).toString(), entry.value(u"canonical"_s).toString(),
        entry.value(u"folder"_s).toString(), entry.value(u"trash"_s).toString(),
        QByteArray::fromHex(entry.value(u"hash"_s).toString().toLatin1())};
    result.directory = entry.value(u"kind"_s).toString() == u"directory"_s;
    result.identity = entry.value(u"identity"_s).toString().toLatin1();
    for (const auto &file : entry.value(u"files"_s).toArray())
        result.files.append(file.toString());
    return result;
}

Result saveTrashBatch(Settings &journal, const QString &token, const QJsonArray &entries) {
    auto next = journal.value;
    if (entries.isEmpty())
        next.remove(token);
    else
        next.insert(token, entries);
    return journal.saveDurable(next);
}

std::optional<MediaError> trashLibraryItem(const LibraryItem &item, const LibraryIndex &index,
                                           Settings &journal, const QString &token,
                                           QJsonArray &batch) {
    if (!item.available || item.unverified || QFileInfo(item.path).isSymLink())
        return MediaError{MediaFailure::Unreadable, {}};
    const auto canonical = libraryCanonicalPath(item.path);
    LibraryTrashEntry entry{item.path, canonical, item.folder, {}, {}};
    if (const auto failure =
            trashVerifiedFile(item.path, item.contentHash, entry.trash, entry.hash))
        return failure;
    auto candidate = batch;
    candidate.append(trashEntryJson(entry));
    if (const auto saved = saveTrashBatch(journal, token, candidate); !saved.ok()) {
        if (const auto rollback = restoreVerifiedTrashFile(entry.trash, entry.path, entry.hash)) {
            qWarning().noquote() << "Library Trash rollback:" << rollback->diagnostic;
            return MediaError{MediaFailure::Io, saved.message,
                              rollback->recoveryPath.isEmpty() ? entry.trash
                                                               : rollback->recoveryPath};
        }
        return MediaError{MediaFailure::Io, saved.message};
    }
    batch = std::move(candidate);
    QString error;
    if (!index.excludeItem(item, &error))
        return MediaError{MediaFailure::Io, error};
    return std::nullopt;
}

const LibraryFolder *holdingLibraryFolder(const LibrarySnapshot &snapshot, const QString &path) {
    const LibraryFolder *holder = nullptr;
    for (const auto &folder : snapshot.folders)
        if (insideDirectory(folder.path, path) &&
            (!holder || folder.path.size() > holder->path.size()))
            holder = &folder;
    return holder;
}

// Moves a folder below a library folder to Trash as one journal entry; the indexed files it held
// leave the Library. `files` receives their number.
std::optional<MediaError> trashLibraryDirectory(const QString &path,
                                                const LibrarySnapshot &snapshot,
                                                const LibraryIndex &index, Settings &journal,
                                                const QString &token, QJsonArray &batch,
                                                uint &files) {
    const auto *root = holdingLibraryFolder(snapshot, path);
    const QFileInfo info(path);
    const auto canonical = libraryCanonicalPath(path);
    const bool libraryRoot =
        std::any_of(snapshot.folders.cbegin(), snapshot.folders.cend(), [&](const auto &folder) {
            return libraryCanonicalPath(folder.path) == canonical;
        });
    if (libraryRoot || !root || !root->available || info.isSymLink() || !info.isDir())
        return MediaError{MediaFailure::Unreadable, {}};
    LibraryTrashEntry entry{path, libraryCanonicalPath(path), root->path, {}, {}};
    entry.directory = true;
    entry.identity = directoryIdentity(path);
    QList<const LibraryItem *> items;
    QList<const LibraryPlaylist *> lists;
    for (const auto &item : snapshot.items)
        if (insideDirectory(path, item.path)) {
            items.append(&item);
            entry.files.append(item.path);
        }
    for (const auto &list : snapshot.playlists)
        if (insideDirectory(path, list.path)) {
            lists.append(&list);
            entry.files.append(list.path);
        }
    if (const auto failure = trashVerifiedDirectory(path, entry.identity, entry.trash))
        return failure;
    auto candidate = batch;
    candidate.append(trashEntryJson(entry));
    if (const auto saved = saveTrashBatch(journal, token, candidate); !saved.ok()) {
        if (const auto rollback =
                restoreVerifiedTrashDirectory(entry.trash, entry.path, entry.identity)) {
            qWarning().noquote() << "Library Trash rollback:" << rollback->diagnostic;
            return MediaError{MediaFailure::Io, saved.message, entry.trash};
        }
        return MediaError{MediaFailure::Io, saved.message};
    }
    batch = std::move(candidate);
    files = uint(entry.files.size());
    // The folder is in Trash and journaled for Undo. A file left in the index shows as missing.
    QString error;
    for (const auto *item : std::as_const(items))
        if (!index.excludeItem(*item, &error))
            qWarning().noquote() << "Library Trash:" << error;
    for (const auto *list : std::as_const(lists))
        if (!index.excludePlaylist(*list, &error))
            qWarning().noquote() << "Library Trash:" << error;
    return std::nullopt;
}

std::optional<MediaError> restoreLibraryTrashDirectory(const LibraryTrashEntry &entry,
                                                       const LibraryIndex &index) {
    // Never replace what now stands at the original path; accept only the same directory.
    if (!directoryIdentity(entry.trash).isEmpty()) {
        if (const auto failed =
                restoreVerifiedTrashDirectory(entry.trash, entry.path, entry.identity))
            return failed;
    } else if (directoryIdentity(entry.path) != entry.identity) {
        return MediaError{MediaFailure::Unreadable, {}};
    }
    QStringList errors;
    for (const auto &file : entry.files) {
        QString error;
        if (!index.restoreItem(file, &error) && !index.indexFile(entry.folder, file, &error))
            errors.append(u"%1: %2"_s.arg(file, deviceReasonText(error)));
    }
    if (!errors.isEmpty())
        return MediaError{MediaFailure::Io, errors.join(u"; "_s)};
    return std::nullopt;
}

QString libraryFileFailureCode(const ItemOutcomes &failures) {
    if (failures.skipped.isEmpty())
        return {};
    const auto reason = failures.skipped.first().reasonKind;
    const bool same = std::all_of(failures.skipped.cbegin(), failures.skipped.cend(),
                                  [&](const auto &row) { return row.reasonKind == reason; });
    if (same && reason == mediaFailureKey(MediaFailure::TrashUnavailable))
        return u"TrashUnavailable"_s;
    if (same && reason == mediaFailureKey(MediaFailure::RestoreConflict))
        return u"RestoreConflict"_s;
    return u"LibraryFileSkipped"_s;
}

bool matchesLibraryTrashConfirmation(const LibraryItem &item, const QString &id,
                                     const QString &expectedPath) {
    return item.id == id && item.path == expectedPath && !item.contentHash.isEmpty() &&
           libraryItemId(item.contentHash, item.path) == id;
}

std::optional<MediaError> restoreLibraryTrashEntry(const LibraryTrashEntry &entry,
                                                   const LibraryIndex &index,
                                                   const LibrarySnapshot &snapshot) {
    const auto root = std::find_if(snapshot.folders.cbegin(), snapshot.folders.cend(),
                                   [&](const auto &folder) { return folder.path == entry.folder; });
    if (root == snapshot.folders.cend() || !root->available || !absolutePath(entry.path) ||
        !absolutePath(entry.trash) || libraryCanonicalPath(entry.path) != entry.canonical)
        return MediaError{MediaFailure::Io, {}};
    if (entry.directory)
        return insideDirectory(entry.folder, entry.path) && !entry.identity.isEmpty()
                   ? restoreLibraryTrashDirectory(entry, index)
                   : std::optional(MediaError{MediaFailure::Io, {}});
    if (!LibraryPolicy().admits(entry.path, entry.folder, root->kind) || entry.hash.isEmpty())
        return MediaError{MediaFailure::Io, {}};
    const auto source = QFileInfo(entry.trash);
    // A durable token may outlive a successful rename if the daemon died before
    // indexing or consuming it. Never overwrite; accept only the same bytes.
    if (source.exists()) {
        if (const auto failed = restoreVerifiedTrashFile(entry.trash, entry.path, entry.hash))
            return failed;
    } else if (QFileInfo(entry.path).isSymLink() || sha256File(entry.path) != entry.hash) {
        return MediaError{MediaFailure::Unreadable, {}};
    }
    QString error;
    if (!index.restoreItem(entry.path, &error) &&
        !index.indexFile(entry.folder, entry.path, &error))
        return MediaError{MediaFailure::Io, error};
    return std::nullopt;
}

WorkResult undoLibraryTrash(const Paths &paths, const QJsonObject &settings,
                            const LibraryReaders &readers, const QStringList &staging,
                            const LibraryIndex &index, const LibrarySnapshot &snapshot,
                            Settings &journal, const QString &token, const std::atomic_bool &cancel,
                            const Report &report) {
    WorkResult out;
    const auto entries = journal.value.value(token).toArray();
    if (entries.isEmpty()) {
        out.result = {u"NotFound"_s, u"Undo token is unknown or already used"_s};
        return out;
    }
    ItemOutcomes failures;
    QJsonArray remaining;
    uint finished = 0, done = 0;
    for (const auto &value : entries) {
        if (cancel.load()) {
            remaining.append(value);
            continue;
        }
        const auto entry = readTrashEntry(value.toObject());
        if (const auto error = restoreLibraryTrashEntry(entry, index, snapshot)) {
            if (!error->diagnostic.isEmpty())
                qWarning().noquote() << "Library Undo:" << error->diagnostic;
            failures.skip({}, error->recoveryPath.isEmpty() ? entry.path : error->recoveryPath, {},
                          userReason(error->kind, MediaOperation::Inspect), {},
                          mediaFailureKey(error->kind));
            remaining.append(value);
        } else {
            // A restored folder counts the files it brings back.
            finished += entry.directory ? std::max(1u, uint(entry.files.size())) : 1u;
        }
        report({entry.path, ++done, uint(entries.size())});
    }
    if (finished) {
        const std::atomic_bool finish{false};
        out = refreshLibrary(paths, settings, false, finish, {}, {}, readers, staging);
        if (const auto saved = saveTrashBatch(journal, token, remaining); !saved.ok()) {
            qWarning().noquote() << "Library Undo:" << saved.message;
            out.result = failed(userReason(MediaFailure::Io, MediaOperation::Inspect));
        }
    }
    if (out.result.ok())
        out.result = cancel.load() ? cancelled()
                                   : outcomeResult(failures, libraryFileFailureCode(failures),
                                                   finished, OutcomeDetailDestination::Message);
    return out;
}

} // namespace

WorkResult runLibraryFileAction(const Paths &paths, const QJsonObject &settings,
                                const LibraryReaders &readers, const QStringList &staging,
                                LibraryFileAction action, QStringList items,
                                const std::atomic_bool &cancel, const Report &report,
                                Settings::Flush journalFlush, const QString &expectedPath) {
    WorkResult out;
    const auto process = deviceMedia(cancel, u"Library file action"_s);
    const LibraryIndex index(paths.library(), readers, process, false, staging,
                             configuredLibraryFolders(settings));
    QString detail;
    const auto snapshot = index.snapshot(&detail);
    if (!snapshot) {
        qWarning().noquote() << "Library file action:" << detail;
        out.result = failed(userReason(MediaFailure::Io, MediaOperation::Scan));
        return out;
    }
    // A folder is confirmed by its path, which is also its ID.
    if (!expectedPath.isEmpty() &&
        (items.size() != 1 ||
         !((items.first() == expectedPath && isLibraryDirectoryId(*snapshot, expectedPath)) ||
           std::any_of(snapshot->items.cbegin(), snapshot->items.cend(), [&](const auto &item) {
               return matchesLibraryTrashConfirmation(item, items.first(), expectedPath);
           })))) {
        out.result = {u"FileChanged"_s, u"The selected Library file changed. No file was moved."_s};
        return out;
    }
    Settings journal(QDir(paths.data).filePath(u"library-trash.json"_s), SettingsFile::DeviceState,
                     std::move(journalFlush));
    const bool trash = action == LibraryFileAction::Trash;
    if (trash || action == LibraryFileAction::UndoTrash) {
        if (const auto loaded = journal.load(); !loaded.ok()) {
            qWarning().noquote() << "Library Trash:" << loaded.message;
            out.result = failed(userReason(MediaFailure::Io, MediaOperation::Inspect));
            return out;
        }
    }
    if (action == LibraryFileAction::UndoTrash)
        return undoLibraryTrash(paths, settings, readers, staging, index, *snapshot, journal,
                                items.first(), cancel, report);
    const auto token = trash ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString{};
    QJsonArray batch;
    // Removing a folder hides each indexed file inside it; Trash moves the folder itself.
    if (action == LibraryFileAction::Remove)
        items = expandLibraryDirectories(*snapshot, items, true);
    items.removeDuplicates();
    ItemOutcomes failures;
    uint done = 0, successful = 0;
    for (const auto &value : items) {
        if (cancel.load())
            break;
        const LibraryItem *item = nullptr;
        bool changed = false;
        uint files = 1;
        auto failure = MediaFailure::Unreadable;
        QString recoveryPath;
        detail.clear();
        if (action == LibraryFileAction::Restore) {
            changed = index.restoreItem(value, &detail).has_value();
        } else if (trash && isLibraryDirectoryId(*snapshot, value)) {
            if (const auto error =
                    trashLibraryDirectory(registeredLibraryDirectory(*snapshot, value), *snapshot,
                                          index, journal, token, batch, files)) {
                failure = error->kind;
                detail = error->diagnostic;
                recoveryPath = error->recoveryPath;
            } else {
                changed = true;
            }
        } else {
            const auto found = std::find_if(snapshot->items.cbegin(), snapshot->items.cend(),
                                            [&](const auto &entry) { return entry.id == value; });
            if (found != snapshot->items.cend()) {
                item = &*found;
                if (trash) {
                    if (const auto error = trashLibraryItem(*item, index, journal, token, batch)) {
                        failure = error->kind;
                        detail = error->diagnostic;
                        recoveryPath = error->recoveryPath;
                    } else {
                        changed = true;
                    }
                } else {
                    changed = index.excludeItem(*item, &detail);
                }
            } else if (!trash) {
                const auto playlist =
                    std::find_if(snapshot->playlists.cbegin(), snapshot->playlists.cend(),
                                 [&](const auto &entry) { return entry.path == value; });
                if (playlist != snapshot->playlists.cend())
                    changed = index.excludePlaylist(*playlist, &detail);
            }
        }
        if (changed) {
            successful += files;
        } else {
            if (!detail.isEmpty())
                qWarning().noquote() << "Library file action:" << detail;
            if (!trash && !detail.isEmpty())
                failure = MediaFailure::Io;
            failures.skip(value,
                          !recoveryPath.isEmpty() ? recoveryPath
                          : item                  ? item->path
                                                  : QString{},
                          item ? item->tags.title : value,
                          userReason(failure, MediaOperation::Scan), {}, mediaFailureKey(failure));
        }
        report({item ? item->tags.title : value, ++done, uint(items.size())});
    }
    if (successful || !batch.isEmpty()) {
        const std::atomic_bool finish{false};
        out = refreshLibrary(paths, settings, false, finish, {}, {}, readers, staging);
        out.pendingLibraryScans.clear();
    }
    if (!batch.isEmpty())
        out.undo = token;
    if (out.result.ok())
        out.result = cancel.load() ? cancelled()
                                   : outcomeResult(failures, libraryFileFailureCode(failures),
                                                   successful, OutcomeDetailDestination::Message);
    return out;
}

static void setVerifiedPreviewMedia(QVariantMap &row, const QString &path,
                                    const QString &deviceMount, const MediaProcess &process,
                                    const ProbeResult *verified) {
    const auto kind = row.value(u"kind"_s).toString();
    if ((kind != u"song"_s && kind != u"music-video"_s) || !QDir::isAbsolutePath(path))
        return;
    const QFileInfo file(path);
    const auto canonical = file.canonicalFilePath();
    if (canonical.isEmpty() || !file.isFile() || !file.isReadable())
        return;
    // Reject both known device mounts and an iPod volume independently indexed as a library.
    const auto volume = QStorageInfo(canonical).rootPath();
    if ((!deviceMount.isEmpty() && canonical.startsWith(deviceMount + u'/')) ||
        (!volume.isEmpty() && QDir(volume).exists(u"iPod_Control"_s)))
        return;

    const bool video = kind == u"music-video"_s;
    const auto probe = verified ? *verified : probeWithDefaultCache(canonical, nullptr, process);
    const auto stream = selectPrimaryStream(probe, video ? StreamType::Video : StreamType::Audio);
    if (!stream || stream->codec.isEmpty() || stream->codec == u"unknown"_s)
        return;
    row.insert(u"previewPath"_s, canonical);
    if (video && stream->width > 0 && stream->height > 0)
        row.insert(u"videoResolution"_s, u"%1x%2"_s.arg(stream->width).arg(stream->height));
}

void setPreviewMedia(QVariantMap &row, const QString &path, const QString &deviceMount,
                     const MediaProcess &process) {
    setVerifiedPreviewMedia(row, path, deviceMount, process, nullptr);
}

QVariantMap libraryFolderRow(const LibraryFolder &folder, uint count) {
    return {{u"id"_s, folder.path},
            {u"kind"_s, u"folder"_s},
            {u"title"_s, folder.path},
            {u"available"_s, folder.available},
            {u"covered"_s, folder.covered},
            {u"folderKind"_s, folderKindKey(folder.kind)},
            {u"count"_s, count},
            {u"state"_s, folder.incomplete ? u"incomplete"_s : QString()},
            {u"issueCount"_s, folder.issueCount},
            {u"reason"_s, folder.incomplete
                              ? u"Incomplete scan (%1 issues)"_s.arg(folder.issueCount)
                          : folder.available ? QString()
                                             : u"Library folder is offline"_s}};
}

Rows libraryFolderRows(const LibrarySnapshot &snapshot) {
    QMap<QString, uint> counts;
    for (const auto &item : snapshot.items)
        ++counts[item.folder];
    Rows rows;
    for (const auto &folder : snapshot.folders) {
        rows.append(libraryFolderRow(folder, counts.value(folder.path)));
    }
    return rows;
}

Progress conversionProgress(Progress progress, QVariantMap item, double fraction) {
    fraction = std::clamp(fraction, 0.0, 1.0);
    item.insert(u"state"_s, u"converting"_s);
    item.insert(u"progress"_s, fraction);
    item.insert(u"itemsDone"_s, progress.done);
    item.insert(u"itemsTotal"_s, progress.total);
    progress.converting = std::move(item);
    if (progress.total)
        progress.fraction = (progress.done + fraction) / progress.total;
    progress.conversion = progress.fraction;
    progress.phase = BackgroundPhase::ConvertMedia;
    return progress;
}

Rows withConvertingTrack(Rows tracks, const QVariantMap &item) {
    if (item.isEmpty())
        return tracks;
    const auto row = std::find_if(tracks.begin(), tracks.end(), [&](const auto &track) {
        return track.value(u"id"_s) == item.value(u"id"_s);
    });
    if (row == tracks.end())
        tracks.append(item);
    else {
        const auto dbid = row->value(u"dbid"_s);
        *row = item;
        if (dbid.isValid())
            row->insert(u"dbid"_s, dbid);
    }
    return tracks;
}

Result cancelled() {
    return {u"Cancelled"_s, u"Cancelled"_s};
}

void useOfflineStaging(WorkResult &out) {
    auto offline = std::exchange(out.offlineStaging, std::nullopt);
    if (!offline)
        return;
    out.tracks = std::move(offline->tracks);
    out.playlists = std::move(offline->playlists);
    out.summaryRemovals = offline->summaryRemovals;
    out.problems.plan.reset();
    out.properties.insert(u"PendingAdds"_s, offline->adds);
    out.properties.insert(u"PendingUpdates"_s, offline->updates);
    out.properties.insert(u"PendingRemoves"_s, offline->removes);
}

QByteArray stagingStamp(const QString &root, const std::atomic_bool *cancel) {
    QMap<QString, QPair<qint64, qint64>> entries;
    const QDir dir(root);
    for (const auto &type : {u"Music"_s, u"Music Videos"_s, u"Playlists"_s}) {
        if (cancel && cancel->load())
            return {};
        const QFileInfo parent(dir.filePath(type));
        if (!parent.isDir() || parent.isSymLink())
            continue;
        entries.insert(type, {parent.lastModified().toMSecsSinceEpoch(), -1});
        QDirIterator files(parent.filePath(),
                           QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            if (cancel && cancel->load())
                return {};
            files.next();
            const auto info = files.fileInfo();
            entries.insert(
                dir.relativeFilePath(info.filePath()),
                {info.lastModified().toMSecsSinceEpoch(), info.isDir() ? -1 : info.size()});
        }
    }
    QByteArray metadata;
    QDataStream stream(&metadata, QIODevice::WriteOnly);
    stream << entries;
    return QCryptographicHash::hash(metadata, QCryptographicHash::Sha256);
}

bool libraryAvailabilityChanged(const Rows &cached, const QList<LibraryFolder> &folders) {
    if (cached.size() != folders.size())
        return true;
    for (qsizetype i = 0; i < folders.size(); ++i) {
        if (cached[i].value(u"id"_s) != folders[i].path ||
            cached[i].value(u"available"_s).toBool() != folders[i].available ||
            cached[i].value(u"covered"_s).toBool() != folders[i].covered ||
            cached[i].value(u"folderKind"_s).toString() != folderKindKey(folders[i].kind))
            return true;
    }
    return false;
}

bool validBackupId(const QString &id) {
    static const QRegularExpression format(u"\\A[0-9]{8}T[0-9]{9}(?:-initial)?\\z"_s);
    return format.match(id).hasMatch();
}

bool hasVerifiedInitialBackup(const QString &id, const QString &verifiedId) {
    return !verifiedId.isEmpty() && id == verifiedId;
}

Result initialBackupGate(const QString &root, const QString &id, QString &verifiedId,
                         BackupSizes &sizes, bool reverify, const std::atomic_bool &cancel,
                         const ReportBackup &report) {
    if (cancel.load())
        return cancelled();
    if (!validBackupId(id) || !id.endsWith(u"-initial"_s) ||
        (!reverify && !hasVerifiedInitialBackup(id, verifiedId))) {
        verifiedId.clear();
        return {u"NeedsInitialBackup"_s, u"A verified initial backup is required"_s};
    }
    const auto guard = [&cancel] { return cancel.load() ? cancelled().message : QString(); };
    const auto path = QDir(root).filePath(id);
    const auto error = reverify ? verifyInitialBackup(path, guard, &sizes, report)
                                : checkInitialBackupSizes(path, sizes, guard, report);
    if (cancel.load())
        return cancelled();
    if (!error.isEmpty()) {
        verifiedId.clear();
        auto result = deviceFailureResult(error, DeviceFailure::BackupFailed, path);
        result.code = u"NeedsInitialBackup"_s;
        return result;
    }
    verifiedId = id;
    return {};
}

QString deviceFolderName(const QString &name, const QString &guid) {
    auto safe = name.trimmed().simplified();
    safe.replace(QRegularExpression(u"[^a-zA-Z0-9 _.-]"_s), u"_"_s);
    safe = safe.left(80);
    return safe.isEmpty() || safe.startsWith(u'.') ? u"iPod "_s + guid : safe;
}

std::optional<QList<LibraryItem>> resolveStageItems(const QList<LibraryItem> &items,
                                                    const QStringList &ids, bool paths) {
    QList<LibraryItem> result;
    QSet<QString> seen;
    for (const auto &id : ids) {
        if (paths && !absolutePath(id))
            return std::nullopt;
        const auto match = std::find_if(items.begin(), items.end(), [&](const auto &item) {
            return item.available && item.kind != LibraryKind::Movie &&
                   (paths ? item.path == QDir::cleanPath(id) : item.id == id);
        });
        if (match == items.end())
            return std::nullopt;
        if (!seen.contains(match->id)) {
            result.append(*match);
            seen.insert(match->id);
        }
    }
    return result;
}

bool validStagePaths(const QStringList &paths) {
    return !paths.isEmpty() && std::all_of(paths.cbegin(), paths.cend(), absolutePath);
}

QString registeredLibraryDirectory(const LibrarySnapshot &snapshot, const QString &requested) {
    if (!QDir::isAbsolutePath(requested) || QDir::cleanPath(requested) != requested)
        return {};
    QStringList roots;
    for (const auto &root : snapshot.folders)
        roots.append(root.path);
    return libraryDirectorySelection(roots, requested).second;
}

bool isLibraryDirectoryId(const LibrarySnapshot &snapshot, const QString &requested) {
    const auto id = registeredLibraryDirectory(snapshot, requested);
    if (!id.startsWith(u'/') || QDir::cleanPath(id) != id)
        return false;
    const auto named = [&](const auto &rows) {
        return std::any_of(rows.cbegin(), rows.cend(),
                           [&](const auto &row) { return row.path == id; });
    };
    if (named(snapshot.items) || named(snapshot.playlists))
        return false;
    const auto holds = [&](const auto &rows) {
        return std::any_of(rows.cbegin(), rows.cend(),
                           [&](const auto &row) { return insideDirectory(id, row.path); });
    };
    // A path that is neither indexed nor a folder (a missing file) is not a folder ID.
    return std::any_of(snapshot.folders.cbegin(), snapshot.folders.cend(), [&](const auto &root) {
        return root.path == id || (insideDirectory(root.path, id) &&
                                   (holds(snapshot.items) || holds(snapshot.playlists) ||
                                    directoryIdentity(id).size()));
    });
}

QStringList expandLibraryDirectories(const LibrarySnapshot &snapshot, const QStringList &ids,
                                     bool playlists) {
    QStringList result;
    for (const auto &id : ids) {
        if (!isLibraryDirectoryId(snapshot, id)) {
            result.append(id);
            continue;
        }
        QList<QPair<QString, QString>> inside; // path, ID
        const auto directory = registeredLibraryDirectory(snapshot, id);
        for (const auto &item : snapshot.items)
            if (item.kind != LibraryKind::Movie && insideDirectory(directory, item.path))
                inside.append({item.path, item.id});
        if (playlists)
            for (const auto &list : snapshot.playlists)
                if (insideDirectory(directory, list.path))
                    inside.append({list.path, list.path});
        std::sort(inside.begin(), inside.end());
        for (const auto &entry : std::as_const(inside))
            result.append(entry.second);
    }
    result.removeDuplicates();
    return result;
}

std::optional<StageSelection> resolveStageSelection(const LibrarySnapshot &snapshot,
                                                    const QStringList &requested, bool paths,
                                                    ItemOutcomes *outcomes) {
    auto ids = paths ? requested : expandLibraryDirectories(snapshot, requested, true);
    if (paths)
        for (auto &path : ids) {
            const auto spelling = registeredLibraryDirectory(snapshot, path);
            if (!spelling.isEmpty())
                path = spelling;
        }
    if (ids.isEmpty())
        return std::nullopt;
    if (paths) {
        if (outcomes) {
            StageSelection selection;
            for (const auto &path : ids) {
                const auto item = resolveStageItems(snapshot.items, {path}, true);
                if (item)
                    selection.items.append(*item);
                else
                    outcomes->skip(path, path, {}, u"Path is no longer available in the library"_s);
            }
            return selection;
        }
        const auto items = resolveStageItems(snapshot.items, ids, true);
        return items ? std::optional(StageSelection{*items, {}}) : std::nullopt;
    }
    QMap<QString, const LibraryItem *> byPath, byId;
    for (const auto &item : snapshot.items) {
        if (item.available && item.kind != LibraryKind::Movie) {
            byPath.insert(item.path, &item);
            byId.insert(item.id, &item);
        }
    }
    QMap<QString, const LibraryPlaylist *> byPlaylist;
    for (const auto &list : snapshot.playlists) {
        if (list.available)
            byPlaylist.insert(list.path, &list);
    }
    StageSelection result;
    QStringList directories;
    for (const auto &id : requested)
        if (isLibraryDirectoryId(snapshot, id))
            directories.append(registeredLibraryDirectory(snapshot, id));
    QSet<QString> seen;
    const auto select = [&](const LibraryItem &item) {
        if (!seen.contains(item.id)) {
            seen.insert(item.id);
            result.items.append(item);
        }
    };
    for (const auto &id : ids) {
        if (const auto *item = byId.value(id)) {
            select(*item);
        } else if (const auto *list = byPlaylist.value(id)) {
            StagedPlaylist playlist{QFileInfo(list->path).completeBaseName(), {}};
            for (const auto &issue : list->content.issues) {
                if (classifyPlaylistEntry(playlistIssueEvidence(issue.kind)) ==
                    PlaylistEntryClass::Uncertain)
                    result.incompletePlaylists.insert(id);
                if (outcomes)
                    outcomes->skip(id, list->path, playlist.name,
                                   u"Invalid playlist entry on line %1: %2"_s.arg(issue.line)
                                       .arg(issue.spelling));
            }
            for (const auto &entry : list->content.entries) {
                const auto path = QDir::cleanPath(entry.localPath);
                if (!requested.contains(id) && !directories.isEmpty() &&
                    std::none_of(
                        directories.cbegin(), directories.cend(),
                        [&](const auto &directory) { return insideDirectory(directory, path); }))
                    continue;
                const auto *member = byPath.value(path);
                const QFileInfo info(path);
                const auto knownUnsupported =
                    snapshot.unsupportedPaths.contains(path) ||
                    (info.isFile() && unsupportedLibraryAudioSuffix(info.suffix()));
                const auto classification =
                    classifyPlaylistEntry(member             ? PlaylistEntryEvidence::ReadableMember
                                          : knownUnsupported ? PlaylistEntryEvidence::Unsupported
                                                             : PlaylistEntryEvidence::Unavailable);
                if (classification == PlaylistEntryClass::Member) {
                    playlist.members.append(member->id);
                    select(*member);
                } else {
                    if (classification == PlaylistEntryClass::Uncertain)
                        result.incompletePlaylists.insert(id);
                    if (outcomes)
                        outcomes->skip(
                            path, path, entry.hint ? entry.hint->title : QString{},
                            (classification == PlaylistEntryClass::Skipped
                                 ? u"Playlist member has an unsupported format: %1"_s
                                 : u"Playlist member is not available in the library: %1"_s)
                                .arg(playlist.name));
                }
            }
            result.playlists.insert(id, playlist);
        } else if (outcomes) {
            const auto former = std::find_if(snapshot.items.cbegin(), snapshot.items.cend(),
                                             [&](const auto &item) { return item.id == id; });
            if (former != snapshot.items.cend())
                outcomes->skip(id, former->path, former->tags.title,
                               u"Library item is unavailable"_s, former->tags.artist());
            else
                outcomes->skip(id, QDir::isAbsolutePath(id) ? id : QString{}, id,
                               u"Item is no longer in the library index"_s);
        } else {
            return std::nullopt;
        }
    }
    return result;
}

StagedRecipeState stagedRecipeState(const QString &recorded, const DerivedRecipes &now) {
    if (now.current.isEmpty())
        return StagedRecipeState::Current;
    if (recorded.isEmpty())
        return now.current == now.legacy ? StagedRecipeState::Record : StagedRecipeState::Stale;
    return recorded == now.current ? StagedRecipeState::Current : StagedRecipeState::Stale;
}

static StageOptions stageOptions(const DeviceRequest &request, const Paths &paths,
                                 const std::atomic_bool &cancel) {
    StageOptions options;
    options.artistAliases = artistAliases(request.appSettings);
    options.cacheDirectory = paths.cache + u"/converted"_s;
    if (request.settings.value(u"videoFraming"_s).toString() == u"whole"_s)
        options.framing = FramingPreference::ShowWholePicture;
    if (request.settings.value(u"audioFormat"_s).toString() == u"mp3"_s)
        options.audioFormat = MusicAudioFormat::Mp3;
    const auto conversion = request.appSettings.value(u"conversion"_s).toObject();
    options.conversion.renderNode =
        conversion.value(u"renderNode"_s).toString(options.conversion.renderNode);
    options.conversion.cancel = &cancel;
    return options;
}

QString linkedStagingPath(const QJsonObject &link, const QByteArray &fingerprint) {
    const auto hex = link.value(u"fingerprint"_s).toString();
    return !fingerprint.isEmpty() && hex == QString::fromLatin1(fingerprint.toHex())
               ? link.value(u"path"_s).toString()
               : QString();
}

Result songsGone() {
    return {u"NotFound"_s, u"Nothing was changed: these songs are no longer on this iPod."_s};
}

bool queuesBehindSync(Operation operation) {
    return operation == Operation::Stage || operation == Operation::StagePaths ||
           operation == Operation::Unstage || operation == Operation::Save ||
           operation == Operation::CleanUp || operation == Operation::Edit ||
           operation == Operation::SavePlaylist;
}

std::optional<EditFields> parseEditFields(const QVariantMap &fields) {
    if (fields.isEmpty())
        return std::nullopt;
    static const QMap<QString, std::optional<QString> StagedItemEdits::*> text{
        {u"title"_s, &StagedItemEdits::title},
        {u"artist"_s, &StagedItemEdits::artist},
        {u"album"_s, &StagedItemEdits::album},
        {u"albumArtist"_s, &StagedItemEdits::albumArtist}};
    EditFields result;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const auto type = it.value().metaType().id();
        const auto key = it.key();
        if (const auto member = text.value(key);
            member && type == QMetaType::QString && !it.value().toString().contains(u'\0')) {
            result.edits.*member = it.value().toString();
        } else if (key == u"coverPath"_s && type == QMetaType::QString &&
                   absolutePath(it.value().toString())) {
            result.edits.coverPath = it.value().toString();
        } else if (key == u"rememberArtistAlias"_s && type == QMetaType::Bool) {
            result.rememberArtistAlias = it.value().toBool();
        } else if ((key == u"trackNumber"_s || key == u"discNumber"_s) && type == QMetaType::UInt &&
                   it.value().toUInt() <= uint(std::numeric_limits<int>::max())) {
            (key == u"trackNumber"_s ? result.edits.trackNumber : result.edits.discNumber) =
                int(it.value().toUInt());
        } else {
            return std::nullopt;
        }
    }
    if ((result.rememberArtistAlias &&
         (!result.edits.artist || stripTransportChars(*result.edits.artist).isEmpty())) ||
        (!result.edits.title && !result.edits.artist && !result.edits.album &&
         !result.edits.albumArtist && !result.edits.trackNumber && !result.edits.discNumber &&
         result.edits.coverPath.isEmpty()))
        return std::nullopt;
    return result;
}

namespace {

// Qt's queued invokeMethod hands the closure to the target thread through an
// uninstrumented event queue. Publish the captured state with an atomic
// release/acquire token so TSan connects the posting thread's writes with the
// receiving thread's reads without suppressing races in application code.
template <typename T> struct Handoff {
    explicit Handoff(T input) : value(std::move(input)) {
        ready.store(1, std::memory_order_release);
    }
    Handoff(const Handoff &other) : value(other.value) {
        ready.store(1, std::memory_order_release);
    }
    Handoff(Handoff &&other) noexcept : value(std::move(other.value)) {
        ready.store(1, std::memory_order_release);
    }
    Handoff &operator=(const Handoff &) = delete;
    Handoff &operator=(Handoff &&) = delete;

    T &acquire() {
        (void)ready.load(std::memory_order_acquire);
        return value;
    }

    T value;
    std::atomic<int> ready{0};
};

struct SubmitMessage {
    QObject *context;
    Work work;
    Done done;
    std::shared_ptr<std::atomic_bool> cancel;
    Report report;
};

struct DoneMessage {
    Done done;
    WorkResult result;
};

void publishMediaWait(const Report &report, const Progress &last, bool waiting) {
    auto progress = last;
    if (waiting)
        progress.phase = BackgroundPhase::WaitingMedia;
    report(progress);
}

} // namespace

Worker::Worker(std::shared_ptr<MediaWorkGate> gate, ArtworkChanged artworkChanged)
    : m_mediaGate(std::move(gate)), m_artworkChanged(std::move(artworkChanged)),
      m_runner(new QObject) {
    m_runner->moveToThread(&m_thread);
    QObject::connect(&m_thread, &QThread::finished, m_runner, &QObject::deleteLater);
    m_thread.start();
}

Worker::~Worker() {
    m_thread.quit();
    m_thread.wait();
}

bool Worker::invoke(const std::function<bool()> &work) {
    if (QThread::currentThread() == &m_thread)
        return work();
    struct Invocation {
        const std::function<bool()> *work;
        bool result = false;
        std::atomic<int> finished{0};
    };
    Invocation invocation{&work};
    const bool posted = QMetaObject::invokeMethod(
        m_runner,
        [gate = m_mediaGate, payload = Handoff<Invocation *>{&invocation}]() mutable {
            const MediaChildScope media(gate ? gate->scheduler() : ScheduleMediaChild{});
            Invocation *call = payload.acquire();
            call->result = (*call->work)();
            core::WritebackQueue::shared().flush();
            call->finished.store(1, std::memory_order_release);
        },
        Qt::BlockingQueuedConnection);
    if (!posted)
        return false;
    (void)invocation.finished.load(std::memory_order_acquire);
    return invocation.result;
}

void Worker::submit(QObject *context, Work work, Done done,
                    std::shared_ptr<std::atomic_bool> cancel, Report report) {
    QMetaObject::invokeMethod(
        m_runner,
        [gate = m_mediaGate, artworkChanged = m_artworkChanged,
         payload = Handoff<SubmitMessage>{SubmitMessage{context, std::move(work), std::move(done),
                                                        std::move(cancel),
                                                        std::move(report)}}]() mutable {
            auto &message = payload.acquire();
            const auto mailbox = std::make_shared<ProgressMailbox>(std::move(message.report));
            const auto postProgress = [context = message.context, mailbox](const Progress &p) {
                postLatestProgress(context, mailbox, p);
            };
            Progress latest;
            const auto report = [&](const Progress &progress) {
                latest = progress;
                postProgress(progress);
            };
            const auto waiting = [&](bool wait) { publishMediaWait(postProgress, latest, wait); };
            const MediaChildScope media(gate ? gate->scheduler(waiting) : ScheduleMediaChild{});
            const auto artwork = artworkChanged ? std::make_unique<ArtworkLookupScope>() : nullptr;
            auto result = message.work(*message.cancel, report);
            const bool pending = artwork && artwork->hasPending();
            if (pending)
                QMetaObject::invokeMethod(message.context,
                                          [artworkChanged] { artworkChanged(true, false); });
            // The job's copies leave no queued cache behind.
            core::WritebackQueue::shared().flush();
            QMetaObject::invokeMethod(
                message.context,
                [done =
                     Handoff<DoneMessage>{DoneMessage{message.done, std::move(result)}}]() mutable {
                    auto &doneMessage = done.acquire();
                    doneMessage.done(std::move(doneMessage.result));
                },
                Qt::QueuedConnection);
            if (pending) {
                // The browse job is already published. Background art shares
                // admission, but must not report progress to a finished job.
                const MediaChildScope artworkMedia(gate ? gate->scheduler() : ScheduleMediaChild{});
                const bool changed = artwork->complete();
                core::WritebackQueue::shared().flush();
                QMetaObject::invokeMethod(
                    message.context, [artworkChanged, changed] { artworkChanged(false, changed); });
            }
        },
        Qt::QueuedConnection);
}

LibraryFolderKinds configuredLibraryFolders(const QJsonObject &settings) {
    LibraryFolderKinds result;
    for (const auto &value : settings.value(u"libraryFolders"_s).toArray()) {
        const auto folder = value.toObject();
        result.insert(folder.value(u"path"_s).toString(),
                      configuredFolderKind(folder).value_or(FolderKind::All));
    }
    return result;
}

bool librarySourcesChanged(const LibraryBrowseCache &cached, const LibrarySnapshot &snapshot) {
    if (libraryAvailabilityChanged(cached.folders, snapshot.folders) ||
        cached.playlists.size() != snapshot.playlists.size())
        return true;
    const auto matches = [](const auto &row, const auto &source, const QString &id) {
        return row.value(u"id"_s) == id && row.value(u"folder"_s) == source.folder &&
               row.value(u"sourceStatus"_s) == sourceStatusKey(source.sourceStatus) &&
               row.value(u"available"_s).toBool() == source.available &&
               (row.value(u"state"_s) == u"unverified"_s) == source.unverified;
    };
    qsizetype i = 0;
    for (const auto &item : snapshot.items) {
        if (item.kind == LibraryKind::Movie)
            continue;
        if (i >= cached.tracks.size() ||
            (item.available && cached.tracks.at(i).value(u"artworkGeneration"_s).toString() !=
                                   sourceArtworkGeneration(item.path)) ||
            !matches(cached.tracks.at(i++), item, item.id))
            return true;
    }
    if (i != cached.tracks.size())
        return true;
    for (qsizetype j = 0; j < snapshot.playlists.size(); ++j) {
        const auto &list = snapshot.playlists.at(j);
        if (!matches(cached.playlists.at(j), list, list.path))
            return true;
    }
    return false;
}

void applyCopyProgress(Progress &progress, const QString &path, CopyEvent event, QVariantMap row,
                       const QString &title) {
    if (!progress.copies)
        progress.copies.emplace();
    auto &copies = *progress.copies;
    if (event == CopyEvent::Copying) {
        copies.copying = path;
    } else {
        copies.copying.clear();
        copies.added.insert(path);
        ++progress.done;
    }
    if (progress.total)
        progress.fraction = (2.0 + double(progress.done) / progress.total) / 7.0;
    progress.current = title;
    if (!row.isEmpty()) {
        row.insert(u"itemsDone"_s, progress.done);
        row.insert(u"itemsTotal"_s, progress.total);
        copies.rows.insert(path, std::move(row));
    }
}

QStringList returnedFolders(const QStringList &folders, const Rows &before, const Rows &now) {
    const auto available = [](const Rows &rows, const QString &folder) {
        return std::ranges::any_of(rows, [&](const auto &row) {
            return row.value(u"id"_s) == folder && row.value(u"available"_s).toBool();
        });
    };
    QStringList result;
    for (const auto &folder : folders)
        if (available(now, folder) && !available(before, folder))
            result.append(folder);
    return result;
}

WorkResult refreshLibrary(const Paths &paths, const QJsonObject &settings, bool scan,
                          const std::atomic_bool &cancel, const Report &report,
                          const QString &onlyFolder, LibraryReaders readers,
                          const QStringList &stagingRoots, const LibraryWrite &write,
                          bool reconcile, const LibraryBrowseCache *cached,
                          const QStringList &verifyRoots) {
    WorkResult out;
    const auto process = deviceMedia(cancel, u"Library scan"_s);
    const auto kinds = configuredLibraryFolders(settings);
    const LibraryIndex index(paths.library(), readers, process, true, stagingRoots,
                             scan || reconcile || settings.contains(u"libraryFolders"_s)
                                 ? std::optional(kinds)
                                 : std::nullopt);
    QString error;
    const auto configured = settings.value(u"libraryFolders"_s).toArray();
    if (scan || reconcile) {
        QSet<QString> desired;
        for (const auto &value : configured)
            desired.insert(value.toObject().value(u"path"_s).toString());
        const auto initialize = [&] {
            const LibraryIndex writable(paths.library());
            return onlyFolder.isEmpty() ? writable.reconcileFolders(desired, &error)
                                        : writable.prepare(&error);
        };
        if (!(write ? write(initialize) : initialize())) {
            out.result = failed(error);
            return out;
        }
    }
    if (scan) {
        for (const auto &value : configured) {
            if (!out.result.ok())
                break;
            if (cancel.load()) {
                out.result = cancelled();
                break;
            }
            const auto folder = value.toObject();
            const auto path = folder.value(u"path"_s).toString();
            if (!onlyFolder.isEmpty() && onlyFolder != path)
                continue;
            const auto kind = configuredFolderKind(folder).value_or(FolderKind::All);
            auto name = QFileInfo(path).fileName();
            if (name.isEmpty())
                name = path;
            const auto reportScan = [&](const LibraryScanProgress &update) {
                if (cancel.load())
                    return false;
                Progress progress{update.currentItem, update.itemsDone, update.itemsTotal,
                                  update.bytesDone, update.bytesTotal};
                using Activity = LibraryScanProgress::Activity;
                progress.phase =
                    update.activity == Activity::List    ? BackgroundPhase::ListLibraryFiles
                    : update.activity == Activity::Write ? BackgroundPhase::IndexLibrary
                                                         : BackgroundPhase::ScanLibrary;
                progress.folderName = name;
                report(progress);
                return true;
            };
            if (!index.scanFolder(path, kind, &error, reportScan, &out.librarySkips, {}, write))
                out.result = cancel.load() ? cancelled() : failed(error);
        }
    }
    if (scan && cancel.load()) {
        out.result = cancelled();
        return out;
    }
    if (scan && report)
        report({.phase = BackgroundPhase::IndexLibrary});
    const auto snapshot = index.snapshot(&error);
    if (!snapshot) {
        if (out.result.ok())
            out.result = failed(error);
        return out;
    }
    out.convertibleFolders = snapshot->convertibleFolders;
    if (!scan && !verifyRoots.isEmpty()) {
        const auto changed = index.changedFolders(
            &error, [&] { return cancel.load(); }, verifyRoots, &out.libraryObservedPaths);
        if (!changed) {
            out.result = cancel.load() ? cancelled() : failed(error);
            return out;
        }
        out.pendingLibraryScans = *changed;
    }
    if (cached && out.pendingLibraryScans.isEmpty() && !librarySourcesChanged(*cached, *snapshot))
        return out;
    if (cached) {
        for (const auto &folder : snapshot->folders) {
            if (!folder.available || folder.covered)
                continue;
            const auto old =
                std::find_if(cached->folders.cbegin(), cached->folders.cend(),
                             [&](const auto &row) { return row.value(u"id"_s) == folder.path; });
            if (old == cached->folders.cend() || !old->value(u"available"_s).toBool() ||
                old->value(u"covered"_s).toBool())
                out.pendingLibraryScans.append(folder.path);
        }
    }
    if (reconcile) {
        QSet<QString> complete;
        for (const auto &folder : snapshot->folders)
            if (folder.covered || !folder.available)
                complete.insert(folder.path);
        for (const auto &value : configured) {
            const auto path = value.toObject().value(u"path"_s).toString();
            if (!complete.contains(path))
                out.pendingLibraryScans.append(path);
        }
    }
    out.pendingLibraryScans.removeDuplicates();
    QMap<QString, QVariantMap> byPath;
    uint done = 0;
    const uint total = uint(snapshot->items.size() + snapshot->playlists.size());
    const auto reportPublication = [&](const QString &current) {
        if (scan && report) {
            Progress progress{current, done, total};
            progress.phase = BackgroundPhase::UpdateLibrary;
            report(progress);
        }
        if (cancel.load()) {
            out.result = cancelled();
            return false;
        }
        return true;
    };
    if (!reportPublication({}))
        return out;
    for (const auto &item : snapshot->items) {
        if (item.kind != LibraryKind::Movie) {
            const auto kind =
                item.kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
            const auto artwork =
                item.available
                    ? trackThumbnail(paths, item.path, kind,
                                     readTags(item.path).value_or(ReadTagsResult{}).cover, process)
                    : QString();
            auto row = libraryTrackRow(item, artwork, process);
            row.insert(u"artworkGeneration"_s,
                       item.available ? sourceArtworkGeneration(item.path) : QString{});
            setLibraryTagCapabilities(row, item, artistAliases(settings), process,
                                      QDir(paths.cache).filePath(u"artwork"_s));
            out.tracks.append(row);
            byPath.insert(item.path, row);
        }
        ++done;
        if (!reportPublication(item.tags.title))
            return out;
    }
    out.folders = libraryFolderRows(*snapshot);
    for (auto &folder : out.folders)
        if (out.pendingLibraryScans.contains(folder.value(u"id"_s).toString()))
            folder.insert(u"covered"_s, false);
    for (const auto &playlist : snapshot->playlists) {
        out.playlists.append(playlistRows({playlist}, byPath, QDir(), true));
        ++done;
        if (!reportPublication(QFileInfo(playlist.path).completeBaseName()))
            return out;
    }
    if (!reportPublication({}))
        return out;
    out.properties.insert(u"LibraryProblems"_s, QVariant::fromValue(outcomeRows(
                                                    snapshot->outcomes, u"LibraryScanSkipped"_s)));
    if (out.result.ok() && !out.librarySkips.isEmpty()) {
        for (auto &item : out.librarySkips.skipped)
            item.reason = libraryScanIssueReason(item.reasonKind);
        out.result = outcomeResult(
            out.librarySkips, u"LibraryScanSkipped"_s,
            std::count_if(snapshot->items.cbegin(), snapshot->items.cend(),
                          [](const auto &item) { return item.available; }) +
                std::count_if(snapshot->playlists.cbegin(), snapshot->playlists.cend(),
                              [](const auto &item) { return item.available; }),
            OutcomeDetailDestination::Problems);
    }
    out.libraryChanged = true;
    return out;
}

WorkResult reconcileLibraryFolderRemoval(const Paths &paths, const QString &folder,
                                         const std::atomic_bool &cancel, const Report &report,
                                         const QJsonObject &settings,
                                         const QStringList &stagingRoots) {
    QString error;
    if (!LibraryIndex(paths.library()).removeFolder(folder, &error)) {
        WorkResult out;
        out.result = failed(error);
        return out;
    }
    return refreshLibrary(paths, settings, false, cancel, report, {}, {}, stagingRoots);
}

DeviceWork::DeviceWork(Paths paths, QString guid, LibraryReaders readers,
                       IndexSavedFile indexSavedFile, Settings::Flush stateFlush,
                       QString clockProgram)
    : m_paths(std::move(paths)), m_libraryReaders(std::move(readers)),
      m_indexSavedFile(std::move(indexSavedFile)), m_guid(std::move(guid)),
      m_state(m_paths.deviceState(m_guid), SettingsFile::DeviceState, std::move(stateFlush)),
      m_clockProgram(std::move(clockProgram)) {}

Result DeviceWork::checkMount(const DeviceRequest &request, bool checkSeat) const {
    if (m_mountCheck)
        return m_mountCheck(request);
    if ((checkSeat && !activeSeat(request.disk)) ||
        !attachmentPresent(request.disk, request.live) || !matchesMount(request.disk, m_mount) ||
        !sameMountedFilesystem(m_mountId, mountId(m_mount), m_guid, request.disk.guid))
        return {u"NotConnected"_s, u"The iPod mount or active seat changed"_s};
    return {};
}

Result DeviceWork::ensureStaging(const DeviceRequest &request) {
    if (m_staging) {
        const auto device = m_staging->readDevice();
        return device && device->guid == m_guid
                   ? Result{}
                   : failed(
                         u"The staging folder identity changed. Reload this iPod before editing."_s);
    }
    auto state = m_state.value;
    auto path = state.value(u"StagingPath"_s).toString();
    if (path.isEmpty()) {
        const auto root = request.appSettings.value(u"stagingRoot"_s).toString(m_paths.staging);
        const auto name = request.settings.value(u"name"_s).toString(u"iPod "_s + m_guid);
        const auto folder = deviceFolderName(name, m_guid);
        path = QDir(root).filePath(folder);
        if (QFileInfo::exists(path))
            path = QDir(root).filePath(folder + u"-"_s + m_guid);
        state.insert(u"StagingPath"_s, path);
    }
    auto staging = std::make_unique<StagingFolder>(
        path, StagingMedia{.artworkCache = QDir(m_paths.cache).filePath(u"artwork"_s)});
    QString error;
    const auto existing = staging->readDevice();
    if ((existing && existing->guid != m_guid) ||
        !staging->initialize(
            existing.value_or(StagingDevice{m_guid, state.value(u"ModelNumber"_s).toString(),
                                            state.value(u"Serial"_s).toString()}),
            &error))
        return failed(error.isEmpty() ? u"Staging belongs to another iPod"_s : error);
    if (const auto saved = m_state.save(state); !saved.ok())
        return saved;
    m_staging = std::move(staging);
    return {};
}

Result DeviceWork::captureBackupState(BackupState &snapshot) const {
    for (const auto &key : restoreStateKeys) {
        if (m_state.value.contains(key))
            snapshot.deviceState.insert(key, m_state.value.value(key));
    }
    const auto path = m_state.value.value(u"StagingPath"_s).toString();
    if (path.isEmpty())
        return {};
    const StagingFolder staging(path);
    QString error;
    const auto device = staging.readDevice(&error);
    if (!device)
        return failed(error);
    if (device->guid != m_guid)
        return failed(u"Staging belongs to another iPod"_s);
    const auto record = staging.readLastSync(&error);
    if (!record)
        return failed(error);
    const auto mounts = staging.readLastSyncMounts(&error);
    if (!mounts)
        return failed(error);
    snapshot.lastSync = *record;
    snapshot.mounts = *mounts;
    return {};
}

void DeviceWork::rememberRead(const DeviceRequest &request, DeviceRead read) {
    if (m_reads.live.lock() != request.live || m_reads.mountId != m_mountId)
        m_reads = {request.live, m_mountId, {}};
    read.stagedFile = FileGeneration::read(read.staged);
    if (read.readAt) // Otherwise the bytes came from a backup, not from the iPod.
        m_reads.tracks.insert(read.source.path, std::move(read));
}

// Whether a staged file still looks as the import left it. The backup checks the bytes, too.
static bool looksUntouched(const QString &path, const std::optional<FileGeneration> &before) {
    const auto now = FileGeneration::read(path);
    return before && now && before->sameMovedObject(*now);
}

// Only what iPut itself read since this iPod was connected and mounted. After a reconnect another
// program may have changed a track without changing its size and time.
FindStoredCopy DeviceWork::storedDeviceCopies(const DeviceRequest &request) const {
    if (m_reads.live.lock() != request.live || m_reads.mountId != m_mountId)
        return {};
    return [tracks = m_reads.tracks](const MountedFileGeneration &file) {
        const auto read = tracks.constFind(file.path);
        return read != tracks.cend() && read->source == file && file.settledAt(read->readAt) &&
                       looksUntouched(read->staged, read->stagedFile)
                   ? std::optional(StoredCopy{read->sha256, read->staged})
                   : std::nullopt;
    };
}

quint64 DeviceWork::storedCopyBytes(const DeviceRequest &request) const {
    const auto stored = storedDeviceCopies(request);
    quint64 bytes = 0;
    for (const auto &track : m_tracks) {
        const auto file = stored && track.filePresent
                              ? MountedFileGeneration::find(m_mount, track.mediaPath)
                              : std::nullopt;
        if (file && stored(*file))
            bytes += quint64(file->size);
    }
    return bytes;
}

Result DeviceWork::backup(const DeviceRequest &request, const std::atomic_bool &cancel,
                          bool initial, QString *dest, const ReportBackup &report,
                          BackupMedia media) {
    if (cancel.load())
        return cancelled();
    if (const auto result = checkMount(request, true); !result.ok())
        return result;
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return {u"NotConnected"_s, u"Cannot bind the iPod backup to its mount"_s};
    return backupMount(mount.path(), request, cancel, initial, dest, report,
                       media == BackupMedia::ImportedCopies ? storedDeviceCopies(request)
                                                            : FindStoredCopy{});
}

Result DeviceWork::backupMount(const QString &mount, const DeviceRequest &request,
                               const std::atomic_bool &cancel, bool initial, QString *dest,
                               const ReportBackup &report, const FindStoredCopy &storedCopy) {
    const auto root = m_paths.backups(m_guid);
    if (!QDir().mkpath(root))
        return failed(u"Cannot create backup directory"_s);
    if (report)
        report({.phase = u"list"_s});
    const auto needed = treeBytes(QDir(mount).filePath(u"iPod_Control"_s), report);
    if (cancel.load())
        return cancelled();
    if (const auto result = checkMount(request); !result.ok())
        return result;
    const QStorageInfo storage(root);
    if (storage.bytesAvailable() >= 0 && needed > quint64(storage.bytesAvailable()))
        return {u"NoSpace"_s, u"Not enough storage space for a full iPod backup"_s};
    const auto id = QDateTime::currentDateTimeUtc().toString(u"yyyyMMdd'T'hhmmsszzz"_s) +
                    (initial ? u"-initial"_s : QString());
    const auto path = QDir(root).filePath(id);
    BackupState snapshot;
    if (const auto captured = captureBackupState(snapshot); !captured.ok())
        return captured;
    Result checked;
    const auto error = createInitialBackup(
        mount, path, m_raw,
        [&] {
            checked = cancel.load() ? cancelled() : checkMount(request);
            return checked.message;
        },
        report, snapshot, {}, storedCopy);
    if (!checked.ok())
        return checked;
    if (!error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::BackupFailed, path);
    if (dest)
        *dest = path;
    return {};
}

bool recoveredDeviceChecksOut(const QString &mount) {
    GpodDatabase db;
    if (!db.open(mount).isEmpty())
        return false;
    const auto count = db.tracks().size();
    db.close();
    if (!verifyDevice(mount, count).ok())
        return false;

    namespace fs = std::filesystem;
    const auto music = QFile::encodeName(QDir(mount).filePath(u"iPod_Control/Music"_s));
    std::error_code error;
    if (!fs::exists(music.constData(), error))
        return !error;
    for (fs::recursive_directory_iterator it(music.constData(), error), end; !error && it != end;
         it.increment(error)) {
        const auto path = QFile::decodeName(it->path().filename().c_str());
        if (!it->is_directory(error) && path.endsWith(u".partial"_s, Qt::CaseInsensitive) &&
            path.contains(u".iput-"_s, Qt::CaseInsensitive))
            return false;
    }
    return !error;
}

static QVariantMap storageFacts(const QStorageInfo &storage) {
    if (!storage.isReady() || storage.bytesAvailable() < 0 || storage.bytesTotal() < 0)
        return {};
    return {{u"CapacityBytes"_s, quint64(storage.bytesTotal())},
            {u"FreeBytes"_s, quint64(storage.bytesAvailable())}};
}

static QVariantMap trackFacts(const QList<DatabaseTrack> &tracks) {
    quint64 music = 0, video = 0;
    uint songs = 0, videos = 0;
    for (const auto &track : tracks) {
        const auto bytes = quint64(qMax<qint64>(0, track.sizeBytes));
        if (track.mediaType == quint32(MediaKind::Music)) {
            music += bytes;
            ++songs;
        } else if (track.mediaType == quint32(MediaKind::MusicVideo)) {
            video += bytes;
            ++videos;
        }
    }
    return {{u"TrackCount"_s, uint(tracks.size())},
            {u"MusicCount"_s, songs},
            {u"VideoCount"_s, videos},
            {u"MusicBytes"_s, music},
            {u"VideoBytes"_s, video}};
}

static std::optional<DeviceCatalog> loadDeviceCatalog(const QString &mount, const QString &staging,
                                                      QString &error, FirstSyncReadSample &read,
                                                      bool useCache = true) {
    if (classifyDeviceDatabase(mount) == DeviceDatabaseState::New)
        return DeviceCatalog{};
    if (useCache && !staging.isEmpty()) {
        StagingFolder state(staging);
        if (state.readDevice()) {
            if (auto hit = state.readDeviceCatalog(mount))
                return hit;
        }
    }
    const OpenMediaGeneration opened(classicDatabasePath(mount), true);
    const auto generation = deviceCatalogGeneration(mount);
    GpodDatabase db;
    QElapsedTimer timer;
    timer.start();
    error = db.open(mount);
    if (!error.isEmpty())
        return std::nullopt;
    DeviceCatalog catalog{{}, db.tracks(), db.playlists()};
    catalog.plays.emplace();
    for (const auto &track : catalog.tracks)
        catalog.plays->insert(track.dbid, track.plays);
    if (const auto device = opened.deviceIdentity(mount)) {
        if (!opened.unchanged() || deviceCatalogGeneration(mount) != generation) {
            error = u"The iPod database changed while being read"_s;
            return std::nullopt;
        }
        catalog.generation = generation;
        read.bytes += quint64(opened.identity->size);
        read.elapsed += std::chrono::nanoseconds(timer.nsecsElapsed());
    }
    return catalog;
}

static bool knownPlayDevice(const Paths &paths, const QString &guid) {
    return PlayHistory(QDir(paths.data).filePath(u"plays.db"_s)).hasDevice(guid);
}

static bool saveDevicePlays(const Paths &paths, const QString &guid, const DeviceCatalog &catalog,
                            const LastSyncRecord &previous, const QJsonObject &state,
                            WorkResult &out,
                            PlayObservationMode mode = PlayObservationMode::Count) {
    QMap<quint64, QStringList> ids;
    const auto links = reverseStagingLinks(state);
    for (auto it = previous.cbegin(); it != previous.cend(); ++it)
        ids[it->dbid].append(links.value(it.key()));
    QString error;
    bool changed = false;
    const PlayHistory history(QDir(paths.data).filePath(u"plays.db"_s));
    // Cached counters are absent, but a newly saved Library link still needs its alias.
    const bool saved =
        catalog.plays ? history.observe(guid, catalog.tracks, ids,
                                        QDateTime::currentSecsSinceEpoch(), &error, &changed, mode)
                      : history.linkLibraryIds(guid, ids, &error, &changed);
    if (!saved) {
        qWarning().noquote() << "Play history:" << error;
        return false;
    }
    out.playsChanged |= changed;
    return true;
}

void DeviceWork::observeMountedPlays(WorkResult &out, PlayObservationMode mode) {
    QString error;
    FirstSyncReadSample read;
    const auto catalog = loadDeviceCatalog(m_mount, {}, error, read, false);
    if (!catalog) {
        qWarning().noquote() << "Play history:" << error;
        return;
    }
    const auto previous = m_staging ? m_staging->readLastSync(&error)
                                    : std::optional<LastSyncRecord>(LastSyncRecord{});
    if (previous)
        saveDevicePlays(m_paths, m_guid, *catalog, *previous, m_state.value, out, mode);
    else
        qWarning().noquote() << "Play history:" << error;
}

bool DeviceWork::shouldObserveBeforeRestore() const {
    const auto restore = m_state.value.value(u"PendingRestore"_s);
    if (!restore.isUndefined() && !restore.toObject().value(u"verified"_s).toBool())
        return false;
    if (!m_state.value.contains(u"PendingPublication"_s))
        return true;
    const auto id =
        m_state.value.value(u"PendingPublication"_s).toObject().value(u"snapshot"_s).toString();
    if (!validBackupId(id) || id.endsWith(u"-initial"_s))
        return false;
    return shouldObserveBeforeRollback(
        classicPlayCountsPath(m_mount),
        classicPlayCountsPath(QDir(m_paths.backups(m_guid)).filePath(id)));
}

QString DeviceWork::restoreWithPlays(WorkResult &out, const std::function<QString()> &restore,
                                     const std::function<QString()> &finish,
                                     PlayObservationMode mode) {
    if (shouldObserveBeforeRestore())
        observeMountedPlays(out);
    if (m_staging)
        m_staging->forgetDeviceCatalog();
    const auto error = restore();
    if (!error.isEmpty())
        return error;
    // Anchor the next difference to the restored device, not a matching old catalog cache.
    observeMountedPlays(out, mode);
    const auto evidence = m_clockRead(m_mount);
    if (const auto saved = rememberClock(evidence, rememberIpodClockRestore(evidence), out);
        !saved.ok())
        qWarning().noquote() << "iPod clock:" << saved.message;
    return finish ? finish() : QString{};
}

Result DeviceWork::readScsiIdentity(const DeviceRequest &request, QString &identityError) {
    const auto capture = m_readSysInfoExtended(request.disk.node);
    m_raw = capture.bytes;
    m_identity = parseIdentity(m_raw, m_guid);
    identityError = capture.error;
    switch (parseVolumeHealth(m_raw)) {
    case VolumeHealth::Corrupt:
        return deviceFailureResult(deviceFailureKey(DeviceFailure::VolumeCorrupt),
                                   DeviceFailure::VolumeCorrupt);
    case VolumeHealth::WrongFormat:
        return deviceFailureResult(deviceFailureKey(DeviceFailure::VolumeWrongFormat),
                                   DeviceFailure::VolumeWrongFormat);
    case VolumeHealth::Ok:
    case VolumeHealth::NotReported:
        return {};
    }
    Q_UNREACHABLE();
}

Result DeviceWork::prepare(const DeviceRequest &request, WorkResult &out,
                           const std::atomic_bool &cancel, const Report &report) {
    const auto previousMount = m_mount;
    const bool resume = request.argument == explicitPrepareArgument;
    if (resume) {
        if (const auto mounted = checkMount(request, true); !mounted.ok())
            return mounted;
    }
    m_mount.clear();
    m_mountId = 0;
    m_verifiedInitial.clear();
    m_reads = {}; // Mount IDs can be used again, so every check starts without trusted reads.
    m_tracks.clear();
    m_plan = {};
    m_identity = {};
    m_raw.clear();
    out.active = activeSeat(request.disk);
    if (!out.active || !attachmentPresent(request.disk, request.live))
        return {u"NotConnected"_s, u"Waiting for an active session on the iPod's seat"_s};
    QString identityError;
    const bool fromFiles = request.disk.identitySource == IdentitySource::DeviceFiles;
    const auto volume = fromFiles ? Result{} : readScsiIdentity(request, identityError);
    if (!attachmentPresent(request.disk, request.live))
        return {u"NotConnected"_s, u"The iPod was unplugged during identity probe"_s};
    if (!volume.ok())
        return volume;
    QString error;
    m_mount = resume ? previousMount : mountDevice(request.disk, request.live, &error);
    if (m_mount.isEmpty())
        return deviceFailureResult(error, DeviceFailure::MountNotReady, request.disk.node);
    m_mount = QFileInfo(m_mount).canonicalFilePath();
    m_mountId = mountId(m_mount);
    if (const auto result = checkMount(request); !result.ok())
        return result;
    if (report)
        report(Progress{.phase = BackgroundPhase::Mount,
                        .observedProperties = storageFacts(QStorageInfo(m_mount))});
    if (fromFiles) {
        const MountHandle mount(m_mount, m_mountId);
        if (mount.path().isEmpty())
            return {u"NotConnected"_s, u"Cannot bind identity to the iPod mount"_s};
        const auto capture = readDeviceFileIdentity(mount.path(), m_guid);
        if (!capture.error.isEmpty())
            return deviceFailureResult(capture.error, DeviceFailure::IdentityUnavailable, m_mount);
        m_raw = capture.extended;
        m_identity = capture.identity;
    }
    out.mountedIdentity = m_identity.hasFireWireGuid();
    if (out.explicitPrepare && !out.mountedIdentity)
        return {u"DeviceIdentityMissing"_s, u"Cannot verify the mounted iPod's identity"_s};
    report({.phase = BackgroundPhase::ReadDevice});
    const bool recovered = stateRecovered(m_state.value);
    if (recovered) {
        if (cancel.load())
            return cancelled();
        const MountHandle mount(m_mount, m_mountId);
        if (mount.path().isEmpty())
            return {u"NotConnected"_s, u"Cannot bind the recovery check to the iPod mount"_s};
        const bool checksOut = recoveredDeviceChecksOut(mount.path());
        if (const auto guarded = checkMount(request); !guarded.ok())
            return guarded;
        if (cancel.load())
            return cancelled();
        if (!checksOut) {
            m_failedRecoveryAttachment = request.live;
            return failed(
                u"iPut's records for this iPod were damaged and the iPod does not check out; restore a backup."_s);
        }
        m_failedRecoveryAttachment.reset();
    }
    Result completion;
    if (verifiedRestorePending(m_state.value)) {
        completion = resumeRestore(request, out, cancel, report);
        if (!completion.ok())
            return completion;
    }
    auto state = m_state.value;
    if (recovered)
        clearRecoveredJournals(state);
    const auto storage = storageFacts(QStorageInfo(m_mount));
    for (auto it = storage.cbegin(); it != storage.cend(); ++it)
        state.insert(it.key(), it.value().toString());
    if (!m_identity.modelNumber.isEmpty()) {
        state.insert(u"ModelNumber"_s, m_identity.modelNumber);
        state.insert(u"ModelName"_s, u"iPod Classic (7th generation)"_s);
    }
    if (!m_identity.serial.isEmpty())
        state.insert(u"Serial"_s, m_identity.serial);
    if (const auto saved = m_state.save(state); !saved.ok())
        return saved;
    const bool setupCompleted = !waitForSetupBeforeImport(request.settings);
    const bool started =
        firstImportStarted(m_state.value, setupCompleted,
                           QFileInfo(m_state.value.value(u"StagingPath"_s).toString()).isDir());
    out.databaseState = classifyDeviceDatabase(m_mount);
    if (*out.databaseState == DeviceDatabaseState::New) {
        // There is no database or media to preserve. Persist the backup exemption
        // only after initialization, so a database appearing meanwhile is protected.
        out.initialBackupSkipped = true;
        out.databaseReadable = false;
        out.problems.plan = Rows{};
        out.problems.imports = Rows{};
        out.problems.staging = Rows{};
        if (!setupCompleted) {
            out.waitingForSetup = true;
            return {};
        }
        state.insert(u"InitialImport"_s, true);
        if (const auto saved = m_state.save(state); !saved.ok())
            return saved;
        return ensureStaging(request);
    }
    const auto initial = state.value(u"InitialBackup"_s).toString();
    const auto reportBackup = [&report](const BackupProgress &p) { report(backupJobProgress(p)); };
    const auto verifyInitialBackup = [&] {
        const auto verified = initialBackupGate(m_paths.backups(m_guid), initial, m_verifiedInitial,
                                                m_backupSizes, true, cancel, reportBackup);
        out.initialBackupChecked = verified.code != u"Cancelled"_s;
        return verified;
    };
    const bool recovering =
        recovered || state.contains(u"PendingPublication"_s) || state.contains(u"PendingRestore"_s);
    FirstSyncReadSample read;
    std::optional<DeviceCatalog> catalog;
    // Only an actual pending import question may defer the normal backup check.
    // Read its catalog first when needed, without inspecting any media.
    const bool mayAsk =
        setupCompleted && firstImportAction(true, started, state.value(u"InitialImport"_s).toBool(),
                                            1) == FirstImportAction::Ask;
    const auto catalogStaging =
        setupCompleted && !mayAsk ? state.value(u"StagingPath"_s).toString() : QString();
    if (!initial.isEmpty() && !recovering && mayAsk &&
        *out.databaseState == DeviceDatabaseState::Ok)
        catalog = loadDeviceCatalog(m_mount, catalogStaging, error, read,
                                    knownPlayDevice(m_paths, m_guid));
    const bool asking = catalog && !catalog->tracks.isEmpty();
    if (!initial.isEmpty() && (recovering || (setupCompleted && !asking))) {
        const auto verified = verifyInitialBackup();
        if (!out.initialBackupChecked)
            return verified;
    }
    if (const auto result = recoverPublication(request, out, report); !result.ok())
        return result;
    if (const auto result = databaseStateResult(*out.databaseState); !result.ok()) {
        out.requiresRestore = !listBackups(m_paths.backups(m_guid)).isEmpty();
        return result;
    }
    // Resuming opens media, starting with the cached catalog.
    if (setupCompleted && started) {
        if (const auto confirmed = confirmFirstImport(m_state); !confirmed.ok()) {
            out.databaseReadable = true; // Checked above; only this record failed.
            return confirmed;
        }
    }
    report({.current = u"iTunesDB"_s, .phase = BackgroundPhase::ReadDevice});
    out.databaseReadable = false;
    if (!catalog)
        catalog = loadDeviceCatalog(m_mount, catalogStaging, error, read,
                                    knownPlayDevice(m_paths, m_guid));
    if (!catalog)
        return failed(error);
    if (const auto saved = rememberIpodName(catalog->playlists, out); !saved.ok())
        return saved;
    refreshClock(out);
    out.databaseReadable = true;
    if (report)
        report(Progress{.phase = BackgroundPhase::ReadDevice,
                        .observedProperties = trackFacts(catalog->tracks)});
    if (cancel.load())
        return cancelled();
    if (!out.mountedIdentity && !identityError.isEmpty())
        return deviceFailureResult(identityError, DeviceFailure::IdentityUnavailable,
                                   request.disk.node);
    const auto action =
        firstImportAction(setupCompleted, started, m_state.value.value(u"InitialImport"_s).toBool(),
                          quint64(catalog->tracks.size()));
    if (action != FirstImportAction::Continue) {
        const auto facts = trackFacts(catalog->tracks);
        out.properties.insert(facts);
        auto observed = m_state.value;
        if (!observed.contains(u"FirstImportStarted"_s))
            observed.insert(u"FirstImportStarted"_s, false);
        for (const auto &key : {u"MusicBytes"_s, u"VideoBytes"_s})
            observed.insert(key, QString::number(facts.value(key).toULongLong()));
        const auto saved = m_state.saveDurable(observed);
        out.waitingForSetup = saved.ok() && action == FirstImportAction::Setup;
        out.waitingForFirstImport = saved.ok() && action == FirstImportAction::Ask;
        if (saved.ok() && !started && !m_state.value.value(u"InitialImport"_s).toBool() &&
            !catalog->tracks.isEmpty()) {
            const auto bytes = facts.value(u"MusicBytes"_s).toULongLong() +
                               facts.value(u"VideoBytes"_s).toULongLong();
            const auto storage = storageFacts(QStorageInfo(m_mount));
            const auto used = storage.value(u"CapacityBytes"_s).toULongLong() -
                              storage.value(u"FreeBytes"_s).toULongLong();
            out.firstImportEstimate = estimateFirstImport(quint64(catalog->tracks.size()), bytes,
                                                          used, loadFirstSyncRates(m_state.value));
        }
        return saved;
    }
    if (!initial.isEmpty() && !out.initialBackupChecked) {
        const auto verified = verifyInitialBackup();
        if (!out.initialBackupChecked)
            return verified;
    }
    out.firstConnect = initial.isEmpty() || !state.value(u"InitialImport"_s).toBool();
    const auto source = out.firstConnect && hasVerifiedInitialBackup(initial, m_verifiedInitial)
                            ? QDir(m_paths.backups(m_guid)).filePath(initial)
                            : QString();
    if (const auto result = ensureStaging(request); !result.ok())
        return result;
    report({.phase = BackgroundPhase::ScanStaging});
    const auto result = plan(request, out, cancel, true, source, report, std::move(catalog), read);
    if (!result.ok())
        return result;
    auto resultWithImports =
        outcomeResult(out.imports, u"ImportSkipped"_s, 1, OutcomeDetailDestination::Problems,
                      u"Imported %1 of %2 tracks"_s.arg(out.importedCount)
                          .arg(out.importedCount + out.imports.skipped.size()));
    resultWithImports.message += completion.message;
    return resultWithImports;
}

Result DeviceWork::finishSetup(const DeviceRequest &request, WorkResult &out,
                               const std::atomic_bool &cancel, const Report &report) {
    if (const auto guarded = checkMount(request, true); !guarded.ok())
        return guarded;
    if (cancel.load())
        return cancelled();
    Settings preferences(m_paths.deviceSettings(m_guid));
    if (const auto loaded = preferences.load(); !loaded.ok())
        return loaded;
    if (!revisionMatches(request.argument, preferences.revision))
        return {u"Conflict"_s, u"Settings changed; read the current revision before editing"_s};
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return {u"NotConnected"_s, u"Cannot bind setup to the iPod mount"_s};
    // For native Apple devices, the probed identity must be installed before
    // libgpod reads it. The state check precedes every write, including identity
    // files.
    const auto current = classifyDeviceDatabase(mount.path());
    if (current != DeviceDatabaseState::New)
        return initializeIpodResult({InitializeIpodFailure::NotNew, current});
    const auto initialized = initializeNewIpod(
        mount.path(), m_guid, request.settings.value(u"name"_s).toString(),
        [&] { return !cancel.load() && checkMount(request, true).ok(); },
        request.disk.identitySource == IdentitySource::DeviceFiles ? QByteArray{} : m_raw);
    if (!initialized.ok())
        return initializeIpodResult(initialized);
    if (!mount.flush())
        return initializeIpodResult({InitializeIpodFailure::Write});
    out.databaseState = DeviceDatabaseState::Ok;
    out.databaseReadable = true;
    auto state = m_state.value;
    state.insert(u"InitialBackupSkipped"_s, true);
    state.insert(u"InitialImport"_s, true);
    if (const auto saved = m_state.saveDurable(state); !saved.ok())
        return saved;
    if (const auto staging = ensureStaging(request); !staging.ok())
        return staging;
    if (const auto planned = plan(request, out, cancel, false, {}, report); !planned.ok())
        return planned;
    return preferences.update(
        request.argument,
        QString::fromUtf8(QJsonDocument(request.settings).toJson(QJsonDocument::Compact)),
        validDeviceSettings, normalizedDeviceSetup);
}

bool initialImportAccounted(qsizetype candidates, qsizetype imported, qsizetype skipped) {
    return imported + skipped == candidates;
}

bool fitsInStaging(qint64 availableBytes, qint64 size) {
    return availableBytes < 0 || size <= availableBytes - stagingReserveBytes;
}

Result importStorageResult(const QString &staging) {
    return failed(u"iPut couldn't write to %1. Check that disk, then try again."_s.arg(staging));
}

DeviceImportProgress::DeviceImportProgress(uint total, quint64 totalBytes, Report report)
    : m_total(total), m_report(std::move(report)) {
    m_progress.phase = BackgroundPhase::ImportDevice;
    m_progress.total = m_total;
    m_progress.totalBytes = totalBytes;
}

void DeviceImportProgress::next(const QString &title, quint64 bytes) {
    endItem();
    m_started = true;
    m_itemBytes = bytes;
    m_progress.current = title;
    publish();
}

void DeviceImportProgress::copied(quint64 bytes) {
    m_progress.bytesRead += bytes;
    // A track that grew is rejected later; until then it must not overrun the total.
    const auto counted = std::min(bytes, m_itemBytes - m_itemRead);
    m_itemRead += counted;
    m_progress.bytes += counted;
    if (m_reported.elapsed() >= 100)
        publish();
}

void DeviceImportProgress::finish() {
    endItem();
    m_progress.current.clear();
    publish();
}

void DeviceImportProgress::endItem() {
    if (!std::exchange(m_started, false))
        return;
    ++m_progress.done;
    m_progress.bytes += m_itemBytes - std::exchange(m_itemRead, 0);
}

void DeviceImportProgress::publish() {
    m_reported.start();
    if (m_progress.totalBytes)
        m_progress.fraction = double(m_progress.bytes) / double(m_progress.totalBytes);
    if (m_report)
        m_report(m_progress);
}

Result DeviceWork::plan(const DeviceRequest &request, WorkResult &out,
                        const std::atomic_bool &cancel, bool import, const QString &backupPath,
                        const Report &report, std::optional<DeviceCatalog> catalog,
                        FirstSyncReadSample read) {
    if (const auto result = checkMount(request); !result.ok())
        return result;
    return planMountedDevice(request, out, cancel, import, backupPath, report, std::move(catalog),
                             read);
}

Result DeviceWork::planMountedDevice(const DeviceRequest &request, WorkResult &out,
                                     const std::atomic_bool &cancel, bool import,
                                     const QString &backupPath, const Report &report,
                                     std::optional<DeviceCatalog> catalog,
                                     FirstSyncReadSample read) {
    QString error;
    const QStorageInfo storage(m_mount);
    auto observed = storageFacts(storage);
    if (report)
        report(Progress{.phase = BackgroundPhase::PreparePlan, .observedProperties = observed});
    out.databaseReadable = false;
    const bool knownPlays = knownPlayDevice(m_paths, m_guid);
    if (!catalog || (!catalog->plays && !knownPlays))
        catalog = loadDeviceCatalog(m_mount, m_state.value.value(u"StagingPath"_s).toString(),
                                    error, read, knownPlays);
    if (!catalog)
        return failed(error);
    if (const auto saved = rememberIpodName(catalog->playlists, out); !saved.ok())
        return saved;
    out.databaseState = classifyDeviceDatabase(m_mount);
    out.databaseReadable = *out.databaseState == DeviceDatabaseState::Ok;
    auto &tracked = catalog->tracks;
    observed.insert(trackFacts(tracked));
    if (report)
        report(Progress{.phase = BackgroundPhase::PreparePlan, .observedProperties = observed});
    m_devicePlaylists.clear();
    for (const auto &list : catalog->playlists)
        m_devicePlaylists.insert(list.id, list);
    const auto previous = m_staging->readLastSync(&error);
    if (!previous)
        return failed(error);
    m_previous = *previous;
    const bool playsSaved =
        saveDevicePlays(m_paths, m_guid, *catalog, m_previous, m_state.value, out);
    QSet<quint64> recorded;
    for (const auto &entry : m_previous)
        recorded.insert(entry.dbid);
    // The unrecorded tracks as this plan sees them; an import must still find the same files.
    QHash<quint64, MountedFileGeneration> unrecorded;
    QSet<qint64> dedupSizes;
    for (const auto &track : tracked) {
        if (!supported(track) || !track.filePresent || recorded.contains(track.dbid))
            continue;
        if (const auto identity = MountedFileGeneration::find(m_mount, track.mediaPath)) {
            unrecorded.insert(track.dbid, *identity);
            dedupSizes.insert(identity->size);
        }
    }
    // These were read before and can't be used. They need no second look at their bytes.
    const auto refusals = m_staging->knownRefusals(tracked, unrecorded);
    out.stagingStamp = stagingStamp(m_state.value.value(u"StagingPath"_s).toString());
    const auto stagingMedia = deviceMedia(cancel, u"Staging scan"_s);
    auto scan = scanStaging(out, error, report, false, stagingMedia, dedupSizes);
    if (!scan)
        return cancel.load() ? cancelled() : failed(error);
    m_snapshot = std::move(scan->tracks);
    if (!storage.isReady() || storage.bytesAvailable() < 0)
        return failed(u"Cannot determine device free space"_s);
    DeviceSnapshot device{{},
                          quint64(storage.bytesAvailable()),
                          storage.fileSystemType(),
                          databaseRewriteBytes(m_mount)};
    m_tracks.clear();
    QSet<quint64> changed;
    for (auto it = m_previous.cbegin(); it != m_previous.cend(); ++it) {
        const auto staged = m_snapshot.value(it.key());
        if (playableStagingTrack(staged) && staged.fingerprint != it->fingerprint)
            changed.insert(it->dbid);
    }
    // Reading an unrecorded track only pays off when a staged file could be its copy. The import
    // hashes the others while it copies them.
    const auto stagedSizes = unrecordedStagingSizes(m_snapshot, m_previous);
    const auto needsFingerprint = [&](const DatabaseTrack &track) {
        const auto file = unrecorded.constFind(track.dbid);
        return supported(track) && track.filePresent &&
               (changed.contains(track.dbid) ||
                (file != unrecorded.cend() && stagedSizes.contains(file->size)));
    };
    QStringList paths;
    QHash<QString, QString> trackTitles;
    for (const auto &track : tracked) {
        if (needsFingerprint(track) && !refusals.contains(track.dbid)) {
            paths.append(track.mediaPath);
            trackTitles.insert(track.mediaPath, stagingTitle(track.tags.title, track.mediaPath));
        }
    }
    paths.removeDuplicates();
    bool readMedia = false; // The short database read alone is too small a sample for a rate.
    const ReportDeviceScan reportChecks = [&](const DeviceScanProgress &scan) {
        if (scan.files.currentItem.isEmpty() && scan.files.itemsDone == scan.files.itemsTotal) {
            readMedia |= scan.bytesRead > 0;
            read.bytes += scan.bytesRead;
            read.elapsed += std::chrono::nanoseconds(scan.readNsecs);
        }
        if (report) {
            const auto &files = scan.files;
            Progress progress{trackTitles.value(files.currentItem), files.itemsDone,
                              files.itemsTotal, scan.bytesDone, scan.bytesTotal};
            if (scan.bytesTotal)
                progress.fraction = double(scan.bytesDone) / scan.bytesTotal;
            progress.phase = BackgroundPhase::CheckDevice;
            progress.bytesRead = scan.bytesRead;
            report(progress);
        }
    };
    const auto fingerprints =
        m_staging->scanDeviceFingerprints(m_mount, paths, reportChecks, stagingMedia);
    if (!fingerprints)
        return cancelled();
    if (!paths.isEmpty() && report)
        report(Progress{.phase = BackgroundPhase::PreparePlan});
    for (auto &track : tracked) {
        if (cancel.load())
            return cancelled();
        if (track.dbid == 0 || m_tracks.contains(track.dbid))
            return failed(u"The iPod database contains invalid or duplicate track IDs"_s);
        if (needsFingerprint(track))
            track.fingerprint = refusals.contains(track.dbid)
                                    ? refusals.value(track.dbid).fingerprint
                                    : fingerprints->value(track.mediaPath);
        m_tracks.insert(track.dbid, track);
        device.tracks.insert(track.dbid, track);
    }
    auto state = m_state.value;
    const auto insertReadRate = [&](QJsonObject &target) {
        if (const auto rate = measuredRate(read.bytes, read.elapsed); readMedia && rate > 0)
            target.insert(u"ReadBytesPerSecond"_s, rate);
    };
    insertReadRate(state);
    for (auto it = observed.cbegin(); it != observed.cend(); ++it)
        state.insert(it.key(), it.value().toString());
    if (const auto saved = m_state.save(state); !saved.ok())
        return saved;
    m_plan = planSync(m_previous, m_snapshot, device, scan->coverage.uncertain);
    if (import) {
        // Sync and Restore still import for their own workflows, but only Prepare
        // owns the persistent problems. Publish only what actually committed.
        const bool preparing = request.operation == Operation::Prepare;
        const auto stagingPath = m_state.value.value(u"StagingPath"_s).toString();
        auto importSkips = preparing ? loadImportSkips(m_state.value) : ImportSkips{};
        const auto saveSkips = [&] {
            auto next = m_state.value;
            storeImportSkips(next, importSkips);
            if (next != m_state.value) {
                if (const auto saved = m_state.save(next); !saved.ok())
                    return saved;
            }
            out.problems.imports = importSkipRows(importSkips);
            return Result{};
        };
        const auto skip = [&](quint64 id, const DatabaseTrack &track, const QString &title,
                              const QString &kind) {
            out.imports.skip(QString::number(id), track.mediaPath, title,
                             importSkipReason(kind, stagingPath), track.tags.artist(), kind);
            if (preparing)
                importSkips.insert(id, out.imports.skipped.last());
        };
        if (preparing) {
            // A previous attempt may have committed the staged association before
            // clearing the skip. Also recognize a track imported by Sync/Restore.
            for (const auto id : m_plan.unchanged)
                importSkips.remove(id);
            if (cancel.load())
                return cancelled();
            if (const auto saved = saveSkips(); !saved.ok())
                return saved;
        }
        auto imported = stringSet(m_state.value.value(u"Imported"_s));
        QList<ImportedFile> files; // Not yet in the scan caches.
        QList<RefusedTrack> refused;
        QSet<QString> ownCopies;
        uint unsaved = 0;
        QStringList unflushed; // Staged files whose records are not saved yet.
        QSet<QString> adopted; // Those of them that an earlier run published.
        bool lostFiles = false;
        // A kill loses at most the tracks since the last save. Their files are found again by size
        // and hash, so they are neither imported twice nor lost.
        const auto saveRecords = [&] {
            if (!std::exchange(unsaved, 0))
                return Result{};
            // The files must survive a power loss before anything says that they are here.
            const auto recording = std::exchange(unflushed, {});
            if (!m_staging->flushFiles(recording))
                return importStorageResult(stagingPath);
            // A record for a file that is gone by now would count as a removal by the user.
            // Without one, the next connection matches or imports the track again. An adopted file
            // must be the one that was matched. A new copy came from the track itself, so an edit
            // since then is a change to that track.
            for (const auto &path : recording) {
                if (adopted.remove(path) ? m_staging->isScannedFile(path, m_snapshot.value(path))
                                         : m_staging->containsItem(path))
                    continue;
                m_previous.remove(path);
                imported.remove(path);
                m_plan.unchanged.remove(path);
                files.removeIf([&](const ImportedFile &file) { return file.path == path; });
                lostFiles = true;
            }
            m_staging->rememberImports(files);
            m_staging->rememberRefusals(std::exchange(refused, {}));
            for (const auto &file : std::as_const(files)) {
                if (!file.copy.generation.isEmpty())
                    ownCopies.insert(file.path);
            }
            files.clear();
            // Store import associations without invalidating the active instance's Trash undo.
            auto next = m_state.value;
            next.insert(u"Imported"_s, strings(imported));
            if (preparing) {
                storeImportSkips(next, importSkips);
                out.problems.imports = importSkipRows(importSkips);
            }
            StagingFolder recordStore(next.value(u"StagingPath"_s).toString());
            // Persist the annotation first: if interrupted, the next run can adopt the copies.
            if (next != m_state.value) {
                if (const auto saved = m_state.save(next); !saved.ok())
                    return saved;
            }
            return recordStore.writeLastSync(m_previous, &error) ? Result{} : failed(error);
        };
        // What an interrupted import published but did not record. A file that came from the
        // Library keeps its own link instead.
        const auto links = reverseStagingLinks(m_state.value);
        for (auto it = m_plan.unchanged.cbegin(); it != m_plan.unchanged.cend(); ++it) {
            if (m_previous.contains(it.key()) || links.contains(it.key()))
                continue;
            m_previous.insert(it.key(), {it.value(), m_snapshot.value(it.key()).fingerprint});
            imported.insert(it.key());
            unflushed.append(it.key());
            adopted.insert(it.key());
            ++unsaved;
        }
        if (const auto saved = saveRecords(); !saved.ok())
            return saved;
        auto candidates = m_plan.imports;
        candidates.removeIf([this](quint64 id) { return !supported(m_tracks.value(id)); });
        quint64 importBytes = 0;
        const auto bytesToRead = [&](quint64 id) {
            return refusals.contains(id) ? 0 : quint64(unrecorded.value(id).size);
        };
        for (const auto id : std::as_const(candidates))
            importBytes += bytesToRead(id);
        DeviceImportProgress importProgress(uint(candidates.size()), importBytes, report);
        qsizetype successful = 0;
        StagingNameAllocator names(m_state.value.value(u"StagingPath"_s).toString());
        if (!candidates.isEmpty())
            m_staging->removeUnfinishedImports();
        bool stagingFailed = false;
        const auto importTrack = [&](quint64 id) -> Result {
            if (cancel.load())
                return cancelled();
            const auto track = m_tracks.value(id);
            const auto title = stagingTitle(track.tags.title, track.mediaPath);
            const auto planned = unrecorded.constFind(id);
            importProgress.next(title, bytesToRead(id));
            const auto now = MountedFileGeneration::find(m_mount, track.mediaPath);
            auto fingerprint = track.fingerprint;
            QString relative, kind;
            ImportedCopy copied;
            if (!now || planned == unrecorded.cend() ||
                (needsFingerprint(track) && fingerprint.isEmpty())) {
                // Without the hash a staged copy could go unnoticed and be imported twice.
                kind = u"fingerprint-unreadable"_s;
            } else if (*now != *planned) {
                kind = u"fingerprint-changed"_s;
            } else if (stagingFailed) {
                kind = mediaFailureKey(MediaFailure::Io);
            } else if (!fingerprint.isEmpty()) {
                // Recover an import interrupted between publishing the file and writing its record.
                for (auto it = m_snapshot.cbegin(); it != m_snapshot.cend(); ++it) {
                    if (it->fingerprint == fingerprint && !m_previous.contains(it.key()) &&
                        !m_plan.unchanged.contains(it.key())) {
                        relative = it.key();
                        adopted.insert(relative);
                        break;
                    }
                }
            }
            if (relative.isEmpty() && kind.isEmpty() && refusals.contains(id))
                kind = refusals.value(id).reason;
            if (relative.isEmpty() && kind.isEmpty() &&
                !fitsInStaging(m_stagingAvailable ? m_stagingAvailable()
                                                  : m_staging->availableBytes(track.tags.kind),
                               planned->size))
                kind = stagingFullKey(); // Not worth reading. Smaller tracks may still fit.
            if (relative.isEmpty() && kind.isEmpty()) {
                const auto process = deviceMedia(cancel, preparing ? u"Prepare"_s : u"Import"_s,
                                                 QString::number(id));
                const DeviceTrackCheck expected{
                    *planned, fingerprint, [&](quint64 bytes) { importProgress.copied(bytes); }};
                const auto copyFrom = [&](const QString &source, bool backup) {
                    const auto path =
                        m_staging->importDeviceTrack(source, track.tags, backup, &error, &names,
                                                     process, &kind, expected, &copied);
                    read.bytes += copied.bytesRead;
                    read.elapsed += std::chrono::nanoseconds(copied.readNsecs);
                    readMedia |= copied.bytesRead > 0;
                    if (path) {
                        relative = *path;
                        fingerprint = copied.fingerprint;
                        kind.clear();
                    }
                };
                // Only a known hash proves that the backup holds this track's current bytes. A
                // resumed first connection can see tracks added since its verified backup.
                if (!backupPath.isEmpty() && !fingerprint.isEmpty())
                    copyFrom(
                        QDir(backupPath).filePath(QDir(m_mount).relativeFilePath(track.mediaPath)),
                        true);
                if (relative.isEmpty() && (kind.isEmpty() || kind.startsWith(u"fingerprint-")))
                    copyFrom(track.mediaPath, false);
                // A file written while it was read could have other bytes now. A backup's time says
                // nothing about the iPod.
                if (relative.isEmpty() && copied.refusal && copied.readAt &&
                    planned->settledAt(copied.readAt))
                    refused.append({*planned, track.tags.kind, copied.refusal->fingerprint,
                                    copied.refusal->reason, copied.refusal->tool});
                if (!relative.isEmpty()) {
                    files.append({relative, copied, *planned});
                    rememberRead(request, {*planned, fingerprint,
                                           QDir(stagingPath).filePath(relative), copied.readAt});
                }
            }
            if (relative.isEmpty()) {
                if (cancel.load())
                    return cancelled();
                if (const auto mounted = checkMount(request); !mounted.ok())
                    return mounted;
                // Every other track would be read from the iPod only to fail in the same place.
                stagingFailed |= copied.stagingFailed;
                if (stagingFailed && preparing)
                    return importStorageResult(stagingPath);
                skip(id, track, title, kind);
                ++unsaved;
                return {};
            }
            m_tracks[id].fingerprint = device.tracks[id].fingerprint = fingerprint;
            m_previous.insert(relative, {id, fingerprint});
            imported.insert(relative);
            unflushed.append(relative);
            importSkips.remove(id);
            ++unsaved;
            ++successful;
            ++out.importedCount;
            return {};
        };
        Result importResult;
        for (const auto id : std::as_const(candidates)) {
            importResult = importTrack(id);
            if (!importResult.ok())
                break;
            if (unsaved >= importRecordBatch) {
                if (const auto saved = saveRecords(); !saved.ok())
                    return saved;
            }
        }
        // However the import ended, what it finished is recorded.
        const auto saved = saveRecords();
        if (!importResult.ok()) {
            if (!saved.ok()) // On a full disk both fail; the reason the import stopped comes first.
                qWarning().noquote() << "Import records:" << saved.message;
            return importResult;
        }
        if (!saved.ok())
            return saved;
        if (!candidates.isEmpty())
            importProgress.finish();
        state = m_state.value;
        insertReadRate(state);
        if (preparing)
            state.insert(u"InitialImport"_s, initialImportAccounted(candidates.size(), successful,
                                                                    out.imports.skipped.size()));
        if (preparing || state != m_state.value) {
            if (const auto saved = m_state.save(state); !saved.ok())
                return saved;
        }
        if (successful || lostFiles) {
            scan = scanStaging(out, error, report, false, stagingMedia, dedupSizes, ownCopies);
            if (!scan)
                return cancel.load() ? cancelled() : failed(error);
            m_snapshot = std::move(scan->tracks);
            m_plan = planSync(m_previous, m_snapshot, device, scan->coverage.uncertain);
        }
    }
    out.problems.plan = problemRows(m_plan, m_identity.hasFireWireGuid());
    out.properties.insert(u"PendingAdds"_s, uint(m_plan.adds.size()));
    out.properties.insert(u"PendingUpdates"_s, uint(m_plan.updates.size()));
    out.properties.insert(u"PendingRemoves"_s, uint(m_plan.removes.size()));
    if (report)
        report(Progress{.phase = BackgroundPhase::PreparePlan});
    const auto result = readStaging(out, *scan, stagingMedia);
    if (result.ok() && !cancel.load()) {
        updateFirstSyncEstimate(request, out, report);
        out.properties.insert(observed);
        if (playsSaved)
            m_staging->saveDeviceCatalog(m_mount, *catalog);
    }
    return result;
}

std::optional<DeviceWork::StagingScan>
DeviceWork::scanStaging(WorkResult &out, QString &error, const Report &report,
                        bool requireReadablePlaylists, const MediaProcess &process,
                        const QSet<qint64> &dedupSizes, const QSet<QString> &ownCopies) {
    ItemOutcomes mediaProblems, playlistProblems, entrySkips;
    StagingScan scan;
    const auto record = m_staging->readLastSync(&error);
    if (!record)
        return std::nullopt;
    const auto links = reverseStagingLinks(m_state.value);
    auto changed = m_stagingWatcher.beginScan(m_state.value.value(u"StagingPath"_s).toString());
    // The import's own writes. The caches hold the identity each file had once it was published,
    // so a later edit is still noticed.
    if (changed)
        changed->subtract(ownCopies);
    auto tracks = m_staging->scan(
        &error,
        [&](const ScanProgress &p) {
            if (report) {
                report(stagingJobProgress(p));
                if (p.currentItem.isEmpty())
                    report(Progress{.phase = BackgroundPhase::PreparePlan});
            }
            return !process.cancelled();
        },
        &mediaProblems, &scan.coverage, process,
        [&](const QString &path, qint64 size) {
            return record->contains(path) || links.contains(path) || dedupSizes.contains(size);
        },
        changed);
    if (!tracks) {
        m_stagingWatcher.scanFailed();
        return std::nullopt;
    }
    scan.tracks = std::move(*tracks);
    const auto linkedPaths = links.keys();
    scan.playlists = m_staging->scanPlaylists(
        &scan.playlistError, &playlistProblems, &entrySkips, requireReadablePlaylists,
        &scan.coverage.uncertain, QSet<QString>(linkedPaths.begin(), linkedPaths.end()));
    if (!scan.playlists)
        return scan; // An incomplete scan can't replace the whole staging category.
    for (const auto &problem : playlistProblems.skipped)
        scan.uncertainPlaylists.insert(problem.id);
    for (const auto &path : playlistIds(m_state.value).keys()) {
        if (isUncertainStagingPath(path, scan.coverage.uncertain))
            scan.uncertainPlaylists.insert(path);
    }
    mediaProblems.skipped.append(playlistProblems.skipped);
    const QDir dir(m_state.value.value(u"StagingPath"_s).toString());
    for (const auto &list : *scan.playlists) {
        const auto path = dir.relativeFilePath(list.path);
        StagedPlaylist staged;
        for (const auto &entry : list.content.entries)
            staged.members.append(dir.relativeFilePath(QDir::cleanPath(entry.localPath)));
        for (const auto &member :
             uncertainPlaylistMembers(staged, scan.tracks, scan.coverage.uncertain)) {
            scan.uncertainPlaylists.insert(path);
            mediaProblems.skip(path, list.path, QFileInfo(list.path).completeBaseName(),
                               u"Unreadable playlist member: %1"_s.arg(member));
        }
    }
    out.problems.staging =
        uncertainStagingRows(uncertainStagingProblems(*record, scan.coverage.uncertain)) +
        outcomeRows(mediaProblems, u"UnreadableStagingItem"_s) +
        outcomeRows(entrySkips, u"PlaylistEntrySkipped"_s);
    return scan;
}

Result DeviceWork::readStaging(WorkResult &out, const StagingScan &scan,
                               const MediaProcess &process) {
    if (process.cancelled())
        return cancelled();
    if (!scan.playlists)
        return failed(scan.playlistError);
    QString undoError;
    const auto undo = m_staging->unstageUndo(&undoError);
    if (!undo)
        return failed(undoError);
    out.unstageUndoDisplay = std::pair{undo->latestToken, undo->latestTitle};
    Rows stagingRows, playlistResults;
    StagedPlaylists stagedPlaylists;
    const QDir dir(m_state.value.value(u"StagingPath"_s).toString());
    const auto imported = stringSet(m_state.value.value(u"Imported"_s));
    const auto links = m_state.value.value(u"LibraryLinks"_s).toObject();
    const auto libraryIds = reverseStagingLinks(m_state.value);
    QMap<QString, QVariantMap> byPath;
    const auto tracks = m_snapshot;
    const auto offlineRemovals =
        confirmedStagingRemovals(m_previous, tracks, scan.coverage.uncertain);
    const auto removals = out.hasPlan()
                              ? QSet<quint64>(m_plan.removes.cbegin(), m_plan.removes.cend())
                              : offlineRemovals;
    // With a plan, also build the last-sync view so detach and eject can show it without a scan.
    Rows offlineRows, offlinePlaylists;
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
        if (process.cancelled())
            return cancelled();
        const auto absolute = dir.filePath(it.key());
        auto tags = it->tags;
        tags.kind = mediaKindForStagingPath(it.key()).value_or(MediaKind::Music);
        const auto assessment =
            cleanTrackTags({tags, {}, {}, {}}, CleanupSurface::Staging, it->hasUsableCover);
        tags.title = stagingTitle(tags.title, it.key());
        auto row = trackRow(it.key(), tags, it->sizeBytes,
                            quint64(std::max<qint64>(0, it->durationMs)), it->embeddedThumbnail);
        if (it->filePresent)
            setVerifiedPreviewMedia(row, absolute, m_mount, process, &it->probe);
        const bool eligible = playableStagingTrack(*it);
        const bool protectedTrack = m_previous.contains(it.key()) &&
                                    isUncertainStagingPath(it.key(), scan.coverage.uncertain);
        row.insert(u"needsInfo"_s, assessment.needsInfo);
        row.insert(u"needsInfoReason"_s, assessment.needsInfoReason);
        row.insert(u"needsInfoLabel"_s, needsInfoLabel(assessment.infoIssues));
        row.insert(u"needsFix"_s, !assessment.changedFields.isEmpty());
        row.insert(u"canCleanUp"_s, true);
        row.insert(u"canEdit"_s, true);
        if (!protectedTrack && !eligible)
            row[u"reason"_s] = it->conversionReason;
        row.insert(u"libraryIds"_s,
                   verifiedLinks(libraryIds.value(it.key()), links, it->fingerprint));
        row.insert(u"canSave"_s, eligible);
        row.insert(u"stageEligible"_s, eligible);
        const bool inRecord = m_previous.contains(it.key());
        if (inRecord)
            row.insert(u"dbid"_s, m_previous.value(it.key()).dbid);
        const bool sameAsRecord =
            inRecord && m_previous.value(it.key()).fingerprint == it->fingerprint;
        const StagingTrackTarget offline{!inRecord, inRecord && !sameAsRecord, sameAsRecord};
        const auto target = out.hasPlan() ? StagingTrackTarget{m_plan.adds.contains(it.key()),
                                                               m_plan.updates.contains(it.key()),
                                                               m_plan.unchanged.contains(it.key())}
                                          : offline;
        const bool wasImported = imported.contains(it.key());
        const auto withTarget = [&](QVariantMap targetRow, const StagingTrackTarget &t) {
            targetRow.insert(u"state"_s,
                             stagingTrackState(protectedTrack, eligible, t, wasImported));
            targetRow.insert(u"synced"_s, stagingTrackSynced(protectedTrack, eligible, t));
            return targetRow;
        };
        if (out.hasPlan())
            offlineRows.append(withTarget(row, offline));
        row = withTarget(std::move(row), target);
        byPath.insert(absolute, row);
        stagingRows.append(row);
    }
    for (auto it = m_previous.cbegin(); it != m_previous.cend(); ++it) {
        if (process.cancelled())
            return cancelled();
        const bool protectedTrack = isUncertainStagingPath(it.key(), scan.coverage.uncertain);
        const bool shown = protectedTrack || removals.contains(it->dbid);
        const bool shownOffline =
            out.hasPlan() && (protectedTrack || offlineRemovals.contains(it->dbid));
        if (tracks.contains(it.key()) || (!shown && !shownOffline))
            continue;
        const auto kind = mediaKindForStagingPath(it.key());
        if (!kind)
            continue;
        auto track = m_tracks.value(it->dbid);
        track.tags.kind = *kind;
        track.tags.title = stagingTitle(track.tags.title, it.key());
        const auto artwork =
            out.hasPlan() && !track.mediaPath.isEmpty()
                ? m_staging->deviceTrackThumbnail(m_mount, track.mediaPath, *kind, process)
                : QString();
        auto row = trackRow(it.key(), track.tags, quint64(std::max<qint64>(0, track.sizeBytes)),
                            quint64(std::max<qint64>(0, track.durationMs)), artwork);
        row.insert(u"state"_s, protectedTrack ? u"added"_s : u"will-be-removed"_s);
        row.insert(u"dbid"_s, it->dbid);
        if (protectedTrack)
            row.insert(u"synced"_s, true);
        else
            row.insert(u"undoToken"_s, undo->tokensByPath.value(it.key()));
        if (shownOffline)
            offlineRows.append(row);
        if (shown)
            stagingRows.append(row);
    }
    if (process.cancelled())
        return cancelled();
    playlistResults = playlistRows(*scan.playlists, byPath, dir, false);
    QHash<QString, QByteArray> playlistFingerprints;
    for (const auto &playlist : *scan.playlists)
        playlistFingerprints.insert(dir.relativeFilePath(playlist.path), playlist.fingerprint);
    const auto ids = playlistIds(m_state.value);
    const auto savedLists = m_state.value.value(u"SyncedPlaylists"_s).toObject();
    for (auto &row : playlistResults) {
        if (process.cancelled())
            return cancelled();
        const auto path = row.value(u"id"_s).toString();
        const auto members = row.value(u"itemIds"_s).toStringList();
        const auto name = row.value(u"title"_s).toString();
        stagedPlaylists.insert(path, {name, members});
        const auto playable =
            std::count_if(members.cbegin(), members.cend(), [&](const auto &member) {
                return playableStagingTrack(m_snapshot.value(member));
            });
        const auto offlineOrdered = playlistTrackIds(members, m_previous, m_snapshot);
        const bool offlineSynced =
            offlineOrdered.size() == playable && savedLists.contains(path) &&
            savedLists.value(path).toArray() == orderedTrackIds(offlineOrdered);
        bool synced = offlineSynced;
        if (out.hasPlan()) {
            LastSyncRecord confirmed;
            for (auto it = m_plan.unchanged.cbegin(); it != m_plan.unchanged.cend(); ++it)
                confirmed.insert(it.key(), {it.value(), m_snapshot.value(it.key()).fingerprint});
            const auto ordered = playlistTrackIds(members, confirmed, m_snapshot);
            const auto device = m_devicePlaylists.value(ids.value(path));
            synced = ordered.size() == playable && device.id && !device.master && !device.special &&
                     device.name == name && device.trackIds == ordered;
        }
        const auto withSynced = [&](QVariantMap targetRow, bool isSynced) {
            targetRow.insert(u"synced"_s, isSynced);
            targetRow.insert(u"state"_s, isSynced || scan.uncertainPlaylists.contains(path)
                                             ? u"none"_s
                                         : ids.contains(path) ? u"will-be-updated"_s
                                                              : u"will-be-added"_s);
            return targetRow;
        };
        row.insert(u"libraryIds"_s,
                   verifiedLinks(libraryIds.value(path), links, playlistFingerprints.value(path)));
        if (out.hasPlan())
            offlinePlaylists.append(withSynced(row, offlineSynced));
        row = withSynced(std::move(row), synced);
    }
    for (auto it = ids.cbegin(); it != ids.cend(); ++it) {
        if (process.cancelled())
            return cancelled();
        const auto list = m_devicePlaylists.value(it.value());
        if (stagedPlaylists.contains(it.key()) || scan.uncertainPlaylists.contains(it.key()))
            continue;
        const auto removed = [&](qsizetype count) {
            return QVariantMap{{u"id"_s, it.key()},
                               {u"kind"_s, u"playlist"_s},
                               {u"title"_s, stagingTitle(list.name, it.key())},
                               {u"count"_s, uint(count)},
                               {u"state"_s, u"will-be-removed"_s},
                               {u"memberIds"_s, QStringList{}},
                               {u"undoToken"_s, undo->tokensByPath.value(it.key())}};
        };
        const auto offlineCount = savedLists.value(it.key()).toArray().size();
        if (!out.hasPlan()) {
            playlistResults.append(removed(offlineCount));
            continue;
        }
        offlinePlaylists.append(removed(offlineCount));
        if (list.id && !list.master && !list.special)
            playlistResults.append(removed(list.trackIds.size()));
    }
    if (process.cancelled())
        return cancelled();
    m_uncertainPlaylists = scan.uncertainPlaylists;
    m_observedMounts = scan.coverage.observedMounts;
    m_playlists = std::move(stagedPlaylists);
    out.tracks.append(std::move(stagingRows));
    out.playlists = std::move(playlistResults);
    out.properties.insert(u"NeedsInfoCount"_s, needsInfoCount(out.tracks));
    out.properties.insert(u"CanCleanUp"_s, !tracks.isEmpty());
    if (!out.hasPlan()) {
        for (const auto &[state, property] : {std::pair{u"will-be-added"_s, u"PendingAdds"_s},
                                              std::pair{u"will-be-updated"_s, u"PendingUpdates"_s}})
            out.properties.insert(property,
                                  uint(std::count_if(out.tracks.cbegin(), out.tracks.cend(),
                                                     [&state](const auto &row) {
                                                         return row.value(u"state"_s) == state;
                                                     })));
    }
    out.properties.insert(u"PendingRemoves"_s, uint(removals.size()));
    out.summaryRemovals = summaryRemovals(uint(removals.size()), ids, m_playlists,
                                          m_uncertainPlaylists, out.hasPlan(), m_devicePlaylists);
    if (out.hasPlan()) {
        OfflineStaging offline{std::move(offlineRows), std::move(offlinePlaylists)};
        for (const auto &row : std::as_const(offline.tracks)) {
            offline.adds += row.value(u"state"_s) == u"will-be-added"_s;
            offline.updates += row.value(u"state"_s) == u"will-be-updated"_s;
        }
        offline.removes = uint(offlineRemovals.size());
        offline.summaryRemovals = summaryRemovals(offline.removes, ids, m_playlists,
                                                  m_uncertainPlaylists, false, m_devicePlaylists);
        out.offlineStaging = std::move(offline);
    }
    out.stagingChanged = true;
    return {};
}

Result DeviceWork::stage(const DeviceRequest &request, WorkResult &out,
                         const std::atomic_bool &cancel, const Report &report) {
    QString error;
    const LibraryIndex index(m_paths.library(), m_libraryReaders, {}, true,
                             request.libraryStagingRoots.value_or(QStringList{}),
                             request.libraryStagingRoots
                                 ? std::optional(configuredLibraryFolders(request.appSettings))
                                 : std::nullopt);
    auto snapshot = index.snapshot(&error);
    if (!snapshot)
        return failed(error);
    const auto chosen = resolveStageSelection(
        *snapshot, request.ids, request.operation == Operation::StagePaths, &out.stageSkips);
    if (!chosen && request.ids.size() == 1 && isLibraryDirectoryId(*snapshot, request.ids.first()))
        return {u"NotFound"_s,
                u"No songs or videos found in %1"_s.arg(QFileInfo(request.ids.first()).fileName())};
    if (!chosen)
        return {request.operation == Operation::StagePaths ? u"InvalidArgument"_s : u"NotFound"_s,
                u"Select available, supported files indexed in a library folder"_s};
    auto options = stageOptions(request, m_paths, cancel);
    const auto stageOperation =
        request.operation == Operation::StagePaths ? u"StagePaths"_s : u"Stage"_s;
    const QDir staging(m_state.value.value(u"StagingPath"_s).toString());
    StagingNameAllocator names(staging.path());
    report({.phase = BackgroundPhase::ScanStaging});
    const auto current =
        scanStaging(out, error, report, false, deviceMedia(cancel, u"Staging scan"_s));
    if (!current)
        return cancel.load() ? cancelled() : failed(error);
    const auto linked = [&](const QString &id) {
        const auto link = m_state.value.value(u"LibraryLinks"_s).toObject().value(id).toObject();
        const auto path = link.value(u"path"_s).toString();
        if (mediaKindForStagingPath(path)) {
            const auto track = current->tracks.value(path);
            return playableStagingTrack(track) ? linkedStagingPath(link, track.fingerprint)
                                               : QString();
        }
        return isStagingPlaylistPath(path) && m_staging->containsItem(path)
                   ? linkedStagingPath(link, sha256File(staging.filePath(path)))
                   : QString();
    };
    QMap<QString, QString> staged;
    uint done = 0;
    const auto total = uint(chosen->items.size() + chosen->playlists.size());
    const auto stageProgress = [&](const QString &item, uint done) {
        return Progress{
            .current = item, .done = done, .total = total, .phase = BackgroundPhase::StageMedia};
    };
    report(stageProgress({}, 0));
    for (const auto &item : chosen->items) {
        if (cancel.load())
            return cancelled();
        const auto title =
            item.tags.title.isEmpty() ? QFileInfo(item.path).fileName() : item.tags.title;
        const auto artworkGeneration = sourceArtworkGeneration(item.path);
        options.reportDiagnostic = mediaDiagnostics(stageOperation, item.id);
        auto progress = stageProgress(title, done);
        report(progress);
        if (const auto existing = linked(item.id); mediaKindForStagingPath(existing)) {
            const auto refreshed =
                refreshLinkedArtwork(item, existing, options, cancel, out.stagingMoves, &error);
            if (!refreshed) {
                if (cancel.load())
                    return cancelled();
                out.stageSkips.skip(item.id, item.path, title, error, item.tags.artist());
                ++done;
                continue;
            }
            staged.insert(item.id, *refreshed);
            ++out.processedCount;
            ++done;
            continue;
        }
        QVariantMap row;
        options.fileProgress = [&](quint64 doneBytes, quint64 totalBytes) {
            auto fileProgress = progress;
            fileProgress.bytes = doneBytes;
            fileProgress.totalBytes = totalBytes;
            report(fileProgress);
        };
        options.conversionEnded = [&] { report(progress); };
        QElapsedTimer encodeTimer;
        options.converting = [&](const QString &relative) {
            auto preparing = progress;
            preparing.phase = BackgroundPhase::ConvertMedia;
            report(preparing);
            row = libraryConversionRow(item, title, relative, cancel, stageOperation);
            report(conversionProgress(progress, row, 0.0));
        };
        options.conversion.progress = [&](const auto &event) {
            if (!encodeTimer.isValid())
                encodeTimer.start();
            if (const auto fraction = progressFraction(event, item.durationMs);
                !row.isEmpty() && fraction) {
                auto converted = conversionProgress(progress, row, *fraction);
                converted.bytes = quint64(event.outputBytes.value_or(0));
                report(converted);
            }
        };
        QString recipe;
        const auto relative = m_staging->stageFromLibrary(item, options, &error, &names, &recipe);
        if (!relative) {
            if (cancel.load())
                return cancelled();
            out.stageSkips.skip(item.id, item.path, title, error, item.tags.artist());
            report(stageProgress(title, ++done));
            continue;
        }
        if (const auto result = rememberLibraryLink(m_state, staging.path(), item.id, *relative,
                                                    false, recipe, artworkGeneration);
            !result.ok())
            return result;
        if (item.kind == LibraryKind::MusicVideo && encodeTimer.isValid() && item.durationMs > 0)
            rememberRate(u"EncodeSecondsPerMediaSecond"_s,
                         double(encodeTimer.nsecsElapsed()) / 1'000'000 / item.durationMs);
        staged.insert(item.id, *relative);
        ++out.processedCount;
        report(stageProgress(title, ++done));
    }
    for (auto it = chosen->playlists.cbegin(); it != chosen->playlists.cend(); ++it) {
        if (cancel.load())
            return cancelled();
        report(stageProgress(it->name, done++));
        QStringList members;
        bool incomplete = chosen->incompletePlaylists.contains(it.key());
        for (const auto &id : it->members) {
            const auto path = staged.value(id);
            if (path.isEmpty())
                incomplete = true;
            else
                members.append(path);
        }
        const auto existing = m_state.value.value(u"LibraryLinks"_s)
                                  .toObject()
                                  .value(it.key())
                                  .toObject()
                                  .value(u"path"_s)
                                  .toString();
        const auto decision = playlistStageDecision(isStagingPlaylistPath(existing) &&
                                                        m_staging->containsItem(existing),
                                                    incomplete, !members.isEmpty());
        if (decision == PlaylistStageDecision::Preserve ||
            decision == PlaylistStageDecision::Reject)
            continue;
        const auto relative = m_staging->stagePlaylist(it->name, members, linked(it.key()), &error);
        if (!relative) {
            out.stageSkips.skip(it.key(), it.key(), it->name, error);
            continue;
        }
        if (const auto result = rememberLibraryLink(m_state, staging.path(), it.key(), *relative);
            !result.ok())
            return result;
        ++out.processedCount;
    }
    return {};
}

std::optional<QString> DeviceWork::refreshLinkedArtwork(const LibraryItem &item,
                                                        const QString &relative,
                                                        const StageOptions &options,
                                                        const std::atomic_bool &cancel,
                                                        StagingMoves &moves, QString *error) {
    const auto link = m_state.value.value(u"LibraryLinks"_s).toObject().value(item.id).toObject();
    const auto identity = sourceArtworkGeneration(item.path);
    if (link.value(u"artworkGeneration"_s).toString() == identity)
        return relative;
    const auto kind =
        item.kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
    const auto process = deviceMedia(cancel, u"Stage artwork"_s, item.id);
    const auto metadata = readTags(item.path);
    const auto cover =
        readArtworkCover(item.path, kind, metadata ? metadata->cover : QByteArray{}, process,
                         QDir(m_paths.cache).filePath(u"artwork"_s), nullptr, false);
    // Absence of fallback art never discards the user's staged cover or edits.
    if (cover.isEmpty())
        return relative;
    const auto root = m_state.value.value(u"StagingPath"_s).toString();
    QTemporaryDir work(QDir(root).filePath(u".iput/restage-art-XXXXXX"_s));
    if (!work.isValid()) {
        if (error)
            *error = work.errorString();
        return std::nullopt;
    }
    const auto path = work.filePath(u"cover.jpg"_s);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(cover) != cover.size()) {
        if (error)
            *error = file.errorString();
        return std::nullopt;
    }
    file.close();
    const auto changed = m_staging->editStagedItem(
        relative, {.coverPath = path}, options.coverNormalizer, error, nullptr, process);
    if (!changed)
        return std::nullopt;
    recordMove(moves, relative, changed->relativePath); // Also if the link can't be saved.
    const auto saved = rememberLibraryLink(m_state, root, item.id, changed->relativePath, false,
                                           link.value(u"recipe"_s).toString(), identity);
    if (!saved.ok()) {
        if (error)
            *error = saved.message;
        return std::nullopt;
    }
    return changed->relativePath;
}

QVariantMap DeviceWork::libraryConversionRow(const LibraryItem &item, const QString &title,
                                             const QString &relative,
                                             const std::atomic_bool &cancel,
                                             const QString &operation) const {
    auto tags = item.tags;
    tags.title = title;
    tags.kind = MediaKind::MusicVideo;
    const auto art = trackThumbnail(m_paths, item.path, tags.kind,
                                    readTags(item.path).value_or(ReadTagsResult{}).cover,
                                    deviceMedia(cancel, operation, item.id));
    auto row = trackRow(relative, tags, quint64(item.sizeBytes), quint64(item.durationMs), art);
    row.insert(u"libraryId"_s, item.id);
    return row;
}

Result DeviceWork::refreshStaleConversions(const DeviceRequest &request,
                                           const std::atomic_bool &cancel, const Report &report) {
    const auto links = m_state.value.value(u"LibraryLinks"_s).toObject();
    QStringList videos;
    for (auto it = links.begin(); it != links.end(); ++it) {
        if (mediaKindForStagingPath(it.value().toObject().value(u"path"_s).toString()) ==
            MediaKind::MusicVideo)
            videos.append(it.key());
    }
    if (videos.isEmpty() || !m_staging)
        return {};
    QString error;
    const auto snapshot =
        LibraryIndex(m_paths.library(), m_libraryReaders, {}, true).snapshot(&error);
    if (!snapshot)
        return failed(error);
    QHash<QString, LibraryItem> items;
    for (const auto &item : snapshot->items)
        items.insert(item.id, item);
    auto options = stageOptions(request, m_paths, cancel);
    const QDir staging(m_state.value.value(u"StagingPath"_s).toString());
    const auto operation = u"Convert again"_s;
    uint done = 0;
    for (const auto &id : videos) {
        if (cancel.load())
            return cancelled();
        const auto link = links.value(id).toObject();
        const auto path = link.value(u"path"_s).toString();
        const auto item = items.value(id);
        options.reportDiagnostic = mediaDiagnostics(operation, id);
        const auto now =
            item.available ? m_staging->derivedRecipes(item, options, &error) : std::nullopt;
        if (cancel.load())
            return cancelled();
        if (!now)
            continue; // Offline or unreadable source: keep the staged copy as it is.
        const auto recorded = link.value(u"recipe"_s).toString();
        const auto state = stagedRecipeState(recorded, *now);
        if (state == StagedRecipeState::Current)
            continue;
        QByteArray fingerprint =
            QByteArray::fromHex(link.value(u"fingerprint"_s).toString().toLatin1());
        if (state == StagedRecipeState::Stale) {
            const auto title =
                item.tags.title.isEmpty() ? QFileInfo(item.path).fileName() : item.tags.title;
            const Progress progress{title, done, uint(videos.size())};
            if (report) {
                auto preparing = progress;
                preparing.phase = BackgroundPhase::ConvertMedia;
                report(preparing);
            }
            const auto row = libraryConversionRow(item, title, path, cancel, operation);
            if (report)
                report(conversionProgress(progress, row, 0.0));
            options.conversion.progress = [&](const EncodeProgress &event) {
                if (const auto fraction = progressFraction(event, item.durationMs);
                    report && fraction)
                    report(conversionProgress(progress, row, *fraction));
            };
            const auto updated =
                m_staging->reconvertStagedItem(item, path, fingerprint, options, &error);
            options.conversion.progress = {};
            ++done;
            if (!updated) {
                if (cancel.load())
                    return cancelled();
                qWarning().noquote() << u"Cannot convert %1 again: %2"_s.arg(path, error);
                continue;
            }
            fingerprint = *updated;
        }
        // A converted copy now matches the current recipe; a legacy one only gets it recorded.
        auto next = m_state.value;
        auto saved = next.value(u"LibraryLinks"_s).toObject();
        saved.insert(id, stagingLink(path, fingerprint, now->current));
        next.insert(u"LibraryLinks"_s, saved);
        if (const auto result = m_state.save(next); !result.ok())
            return result;
    }
    return {};
}

Result DeviceWork::local(const DeviceRequest &request, WorkResult &out,
                         const std::atomic_bool &cancel, const Report &report) {
    if (const auto result = ensureStaging(request); !result.ok())
        return result;
    const auto operation = request.operation;
    const auto refresh = operation == Operation::Refresh;
    const Report &scanProgress = report;
    if (refresh) {
        if (const auto result = refreshStaleConversions(request, cancel, report); !result.ok())
            return result;
    }
    QString error;
    Result result;
    bool playlistCommitted = false;
    const auto process = deviceMedia(cancel, u"Staging scan"_s);
    const LibraryIndex index(m_paths.library(), {}, process, true);
    if (!refresh)
        report({.phase = BackgroundPhase::UpdateStaging});
    if (operation == Operation::Stage || operation == Operation::StagePaths) {
        result = stage(request, out, cancel, report);
    } else if (operation == Operation::SavePlaylist) {
        const auto doc = QJsonDocument::fromJson(request.argument.toUtf8()).object();
        if (cancel.load())
            return cancelled();
        bool publicationStarted = false;
        const auto saved = m_staging->savePlaylist(
            doc.value(u"id"_s).toString(), doc.value(u"revision"_s).toString(),
            doc.value(u"name"_s).toString(), request.ids, &error, [&] {
                publicationStarted = !cancel.load() && (!request.beginSyncPublication ||
                                                        request.beginSyncPublication());
                return publicationStarted;
            });
        if (!saved) {
            qWarning().noquote() << "Playlist save:" << error;
            if (cancel.load() && !publicationStarted)
                return cancelled();
            result = cancel.load() ? cancelled() : failed(error);
        } else
            playlistCommitted = true;
    } else if (operation == Operation::CleanUp || operation == Operation::Edit) {
        result = rewrite(request, out, cancel, report);
    } else if (operation == Operation::Unstage) {
        const QSet<QString> unique(request.ids.cbegin(), request.ids.cend());
        for (const auto &id : unique) {
            if (!m_staging->containsItem(id))
                return {u"NotFound"_s, u"Staging item not found: "_s + id};
        }
        const auto batch = QUuid::createUuid();
        for (const auto &id : unique) {
            if (cancel.load()) {
                result = {u"Cancelled"_s,
                          u"Cancelled after moving %1 item(s) to Trash"_s.arg(out.processedCount)};
                break;
            }
            const auto token = m_staging->unstage(id, &error, batch);
            if (!token) {
                result = failed(error);
                break;
            }
            recordMove(out.stagingMoves, id, {});
            ++out.processedCount;
            if (report)
                report({.current = id,
                        .done = uint(out.processedCount),
                        .total = uint(unique.size()),
                        .phase = BackgroundPhase::UpdateStaging});
        }
        if (!result.ok() && result.code != u"Cancelled"_s) {
            if (out.processedCount) {
                QString rollback;
                QStringList restored;
                if (!m_staging->undoUnstage(batch, &rollback, &restored)) {
                    result.message += u"; file remains in Trash: "_s + deviceReasonText(rollback);
                    out.undo = batch.toString(QUuid::WithoutBraces);
                }
                forgetRestored(out.stagingMoves, restored);
            }
        } else if (out.processedCount) {
            out.undo = batch.toString(QUuid::WithoutBraces);
        }
    } else if (operation == Operation::Undo) {
        if (!m_staging->undoUnstage(QUuid::fromString(request.argument), &error))
            result = {u"NotFound"_s, deviceReasonText(error)};
    } else if (operation == Operation::Save && request.ids.isEmpty()) {
        result = songsGone();
    } else if (operation == Operation::Save) {
        auto progress = initialBackgroundProgress(operation);
        progress.total = uint(request.ids.size());
        const auto itemDone = [&progress, &report] {
            ++progress.done;
            report(progress);
        };
        const QDir staging(m_state.value.value(u"StagingPath"_s).toString());
        const auto links = m_state.value.value(u"LibraryLinks"_s).toObject();
        const auto byPath = reverseStagingLinks(m_state.value);
        const LibraryIndex provenance(
            m_paths.library(), {}, {}, true, request.libraryStagingRoots.value_or(QStringList{}),
            request.libraryStagingRoots
                ? std::optional(configuredLibraryFolders(request.appSettings))
                : std::nullopt);
        StagingNameAllocator names(QDir::cleanPath(request.argument));
        for (const auto &id : request.ids) {
            if (cancel.load()) {
                result = cancelled();
                break;
            }
            progress.current = QFileInfo(id).fileName();
            report(progress);
            const auto path = staging.filePath(id);
            const auto originIds = byPath.value(id);
            if (!originIds.isEmpty() && mediaKindForStagingPath(id) &&
                m_staging->containsItem(id)) {
                const auto source = OpenMediaGeneration(path);
                const auto fingerprint = sha256File(source.descriptorPath());
                const auto verified = verifiedLinks(originIds, links, fingerprint);
                if (!verified.isEmpty()) {
                    const auto snapshot = provenance.snapshot();
                    const auto origin =
                        snapshot ? eligibleSaveOrigin(*snapshot, verified) : std::nullopt;
                    if (!origin || !source.unchanged()) {
                        out.saveSkips.skip(
                            id, path, QFileInfo(id).completeBaseName(),
                            u"No unambiguous available library original was found"_s);
                    } else {
                        result = rememberLibraryLink(m_state, staging.path(), *origin, id, true);
                        if (!result.ok())
                            break;
                        ++out.processedCount;
                    }
                    itemDone();
                    continue;
                }
            }
            const auto saved = m_staging->publishToLibrary(
                id, request.argument, index, &error, &names, deviceMedia(cancel, u"Save"_s, id));
            if (cancel.load() && !saved) {
                result = cancelled();
                break;
            }
            if (!saved) {
                out.saveSkips.skip(id, path, QFileInfo(id).completeBaseName(), error);
                itemDone();
                continue;
            }
            error.clear();
            const auto item = m_indexSavedFile
                                  ? m_indexSavedFile(request.argument, *saved, request, &error)
                                  : std::optional<LibraryItem>{};
            if (!item) {
                if (!out.publicationNotice.isEmpty())
                    out.publicationNotice += u'\n';
                out.publicationNotice +=
                    u"Saved %1; it will appear after the next rescan."_s.arg(*saved);
                if (!error.isEmpty())
                    qWarning().noquote() << *saved << error;
                ++out.processedCount;
                itemDone();
                continue;
            }
            out.libraryChanged = true;
            result = rememberLibraryLink(m_state, staging.path(), item->id, id, true);
            if (!result.ok())
                break;
            ++out.processedCount;
            itemDone();
        }
    }
    const std::atomic_bool refreshCancel{false};
    const auto refreshed =
        reconcileStaging(request, out, refresh ? cancel : refreshCancel, scanProgress);
    if (playlistCommitted && !refreshed.ok()) {
        qWarning().noquote() << "Playlist committed; projection refresh failed:"
                             << refreshed.message;
        out.stagingChanged = false;
        out.stagingInvalidated = true;
        out.tracks.clear();
        out.playlists.clear();
        out.offlineStaging.reset();
        out.problems.plan.reset();
        ItemOutcomes problems;
        problems.skip(
            {}, m_state.value.value(u"StagingPath"_s).toString(), {},
            u"The playlist was saved, but the iPod folder could not be refreshed. iPut will retry; check the folder if this persists."_s);
        out.problems.staging = outcomeRows(problems, u"UnreadableStagingItem"_s);
        out.publicationNotice =
            u"Playlist saved. The iPod folder could not be refreshed; iPut will retry."_s;
        for (const auto &key :
             {u"PendingAdds"_s, u"PendingUpdates"_s, u"PendingRemoves"_s, u"NeedsInfoCount"_s})
            out.properties.insert(key, 0u);
        out.properties.insert(u"CanCleanUp"_s, false);
        out.properties.insert(u"PlanSummary"_s, QString{});
        m_plan = {};
        m_snapshot.clear();
        m_playlists.clear();
        m_stagingWatcher.scanFailed();
        return result;
    }
    if (operation == Operation::Unstage && result.ok() && !refreshed.ok()) {
        qWarning().noquote() << refreshed.message;
        return result; // The move completed; the client must receive the undo token.
    }
    return result.ok() ? refreshed : result;
}

Result DeviceWork::reconcileStaging(const DeviceRequest &request, WorkResult &out,
                                    const std::atomic_bool &cancel, const Report &report) {
    report({.phase = BackgroundPhase::ScanStaging});
    // Do not import in response to a local edit. In particular, undo stays valid until sync.
    if (checkMount(request).ok()) {
        return plan(request, out, cancel, false, {}, report);
    }
    out.stagingStamp = stagingStamp(m_state.value.value(u"StagingPath"_s).toString());
    QString error;
    const auto processScan = deviceMedia(cancel, u"Staging scan"_s);
    auto scan = scanStaging(out, error, report, false, processScan);
    if (!scan)
        return cancel.load() ? cancelled() : failed(error);
    m_snapshot = std::move(scan->tracks);
    const auto previous = m_staging->readLastSync(&error);
    if (!previous)
        return failed(error);
    m_previous = *previous;
    report({.phase = BackgroundPhase::UpdateStaging});
    return readStaging(out, *scan, {&cancel});
}

Result DeviceWork::rewrite(const DeviceRequest &request, WorkResult &out,
                           const std::atomic_bool &cancel, const Report &report) {
    const QDir root(m_state.value.value(u"StagingPath"_s).toString());
    StagingNameAllocator names(root.path());
    QString error;
    QStringList paths;
    if (request.operation == Operation::Edit) {
        if (request.ids.isEmpty())
            return songsGone();
        if (request.ids.size() != 1 || !request.edit)
            return {u"InvalidArgument"_s,
                    u"Expected one staged media item and valid edit fields"_s};
        const auto id = request.ids.first();
        if (!mediaKindForStagingPath(id) || !m_staging->containsItem(id))
            return {u"NotFound"_s, u"Staging media item not found: "_s + id};
        paths = {id};
    } else {
        const auto scan = scanStaging(out, error, {}, true, deviceMedia(cancel, u"Staging scan"_s));
        if (!scan)
            return cancel.load() ? cancelled() : failed(error);
        if (!scan->playlists)
            return failed(scan->playlistError);
        Rows tracks;
        QMap<QString, QVariantMap> byPath;
        for (auto it = scan->tracks.cbegin(); it != scan->tracks.cend(); ++it) {
            const auto absolute = root.filePath(it.key());
            auto tags = readTags(absolute).value_or(ReadTagsResult{}).tags;
            tags.kind = *mediaKindForStagingPath(it.key());
            const auto row = trackRow(it.key(), tags, it->sizeBytes, 0);
            tracks.append(row);
            byPath.insert(absolute, row);
        }
        const auto selected =
            cleanupSelection(tracks, playlistRows(*scan->playlists, byPath, root, false),
                             request.argument, request.ids);
        if (!selected)
            return songsGone();
        paths = *selected;
    }

    const auto aliases = artistAliases(request.appSettings);
    auto progress = initialBackgroundProgress(request.operation);
    progress.total = uint(paths.size());
    QStringList problems;
    for (const auto &path : paths) {
        if (cancel.load())
            return cancelled();
        progress.current = QFileInfo(path).fileName();
        report(progress);
        const auto previous = rewriteFingerprints(m_state, root, path);
        const auto process = deviceMedia(cancel, request.edit ? u"Edit"_s : u"Fix"_s, path);
        const auto change =
            request.edit ? m_staging->editStagedItem(path, request.edit->edits, normalizeCoverArt,
                                                     &error, &names, process)
                         : m_staging->cleanUpStagedItem(path, aliases, normalizeCoverArt, &error,
                                                        &names, process);
        if (!change) {
            if (cancel.load())
                return cancelled();
            problems.append(path + u": "_s + deviceReasonText(error));
        } else {
            if (request.edit && request.edit->rememberArtistAlias &&
                change->oldArtist != change->artist)
                out.rememberedAlias = {change->oldArtist, change->artist};
            recordMove(out.stagingMoves, path, change->relativePath);
            const auto migrated =
                migrateRewriteState(m_state, root, path, change->relativePath, previous);
            if (!migrated.ok())
                problems.append(path + u": "_s + migrated.message);
        }
        ++progress.done;
        report(progress);
    }
    return problems.isEmpty() ? Result{} : failed(problems.join(u"; "_s));
}

Result DeviceWork::cleanCreatedMedia(const DeviceRequest &request, const MountHandle &mount,
                                     QString &notice, const Report &report) {
    if (stateRecovered(m_state.value) || !m_state.value.contains(u"PendingPublication"_s))
        return {};
    const auto journal = m_state.value.value(u"PendingPublication"_s).toObject();
    const auto snapshot = journal.value(u"snapshot"_s).toString();
    const auto entries = journal.value(u"created"_s);
    if (!validBackupId(snapshot) || snapshot.endsWith(u"-initial"_s) || !entries.isObject())
        return failed(u"Invalid pending publication journal: %1"_s.arg(snapshot));
    const auto bound = mount.path();
    if (report)
        report({.phase = BackgroundPhase::VerifyDevice});
    if (const auto guarded = checkMount(request); !guarded.ok())
        return guarded;
    GpodDatabase db;
    if (const auto opened = db.open(bound); !opened.isEmpty())
        return failed(opened);
    QSet<QString> referenced;
    const auto tracks = db.tracks();
    uint checked = 0;
    for (const auto &track : tracks) {
        if (report)
            report({.current = track.tags.title,
                    .done = checked++,
                    .total = uint(tracks.size()),
                    .phase = BackgroundPhase::VerifyDevice});
        if (!track.filePresent)
            return failed(
                u"Restored database references missing media: %1"_s.arg(track.tags.title));
        referenced.insert(retiredRelative(bound, track.mediaPath).toCaseFolded());
    }
    db.close();

    const QDir device(bound);
    const auto canonical = QFileInfo(bound).canonicalFilePath();
    const QRegularExpression nonce(u"\\A[0-9a-f]{16}\\.partial\\z"_s);
    const auto copies = entries.toObject();
    Progress progress{.total = uint(copies.size()), .phase = BackgroundPhase::CleanDevice};
    if (report)
        report(progress);
    for (auto it = copies.begin(); it != copies.end(); ++it) {
        const auto row = it.value().toObject();
        const auto final = row.value(u"path"_s).toString();
        const auto partial = row.value(u"partial"_s).toString();
        const auto expectedHex = row.value(u"sha256"_s).toString().toLatin1();
        const auto hash = QByteArray::fromHex(expectedHex);
        const auto status = row.value(u"state"_s).toString();
        const auto prefix = final + u".iput-"_s + snapshot + u'-';
        if (it.key() != final || final.isEmpty() || partial.isEmpty() ||
            retiredRelative(bound, device.filePath(final)) != final ||
            retiredRelative(bound, device.filePath(partial)) != partial ||
            !partial.startsWith(prefix) || !nonce.match(partial.mid(prefix.size())).hasMatch() ||
            hash.size() != 32 || hash.toHex() != expectedHex ||
            (status != u"intent"_s && status != u"published"_s))
            return failed(u"Unsafe created-media entry in publication journal: %1"_s.arg(it.key()));
        for (const auto &relative : {partial, final}) {
            progress.current = relative;
            progress.bytes = progress.totalBytes = 0;
            if (report)
                report(progress);
            if (const auto guarded = checkMount(request); !guarded.ok())
                return guarded;
            const QFileInfo file(device.filePath(relative));
            if (file.isSymLink() ||
                (file.exists() && (!file.isFile() || canonical.isEmpty() ||
                                   file.canonicalFilePath() != QDir(canonical).filePath(relative))))
                return failed(u"Unsafe created-media path: %1"_s.arg(relative));
            if (!file.exists())
                continue;
            const bool isReferenced = referenced.contains(relative.toCaseFolded());
            const auto read = [&](quint64 bytes) {
                progress.bytes += bytes;
                progress.bytesRead += bytes;
                if (report)
                    report(progress);
            };
            progress.totalBytes = quint64(qMax<qint64>(0, file.size()));
            const bool remove =
                relative == partial
                    ? !isReferenced
                    : rollbackDeletesFinal(status == u"published"_s, isReferenced,
                                           !isReferenced && status == u"published"_s
                                               ? sha256FileProgress(file.filePath(), read)
                                               : QByteArray{},
                                           hash);
            if (!remove) {
                if (!isReferenced || status == u"intent"_s) {
                    if (!notice.isEmpty())
                        notice += u'\n';
                    notice += u"Left on the iPod: %1"_s.arg(relative);
                }
                continue;
            }
            if (const auto guarded = checkMount(request); !guarded.ok())
                return guarded;
            if (!QFile::remove(file.filePath()))
                return failed(u"Cannot remove unpublished iPod media: %1"_s.arg(relative));
        }
        ++progress.done;
    }
    if (!mount.flush())
        return failed(u"Cannot flush publication cleanup"_s);
    return {};
}

Result DeviceWork::recoverPublication(const DeviceRequest &request, WorkResult &out,
                                      const Report &report) {
    if (!trustedRestoreRequired(m_state.value))
        return {};
    if (m_state.value.contains(u"PendingRestore"_s)) {
        const auto restore = m_state.value.value(u"PendingRestore"_s).toObject();
        return failed(
            u"The last restore did not finish: %1"_s.arg(restore.value(u"backup"_s).toString()));
    }
    const auto id =
        m_state.value.value(u"PendingPublication"_s).toObject().value(u"snapshot"_s).toString();
    const auto failure = [&](const QString &detail) {
        return deviceFailureResult(detail, DeviceFailure::RestoreFailed, id);
    };
    if (!validBackupId(id) || id.endsWith(u"-initial"_s))
        return failure(u"Invalid publication snapshot"_s);
    if (!m_identity.hasFireWireGuid())
        return failure(u"Cannot verify the mounted iPod's identity"_s);
    if (const auto guarded = checkMount(request); !guarded.ok())
        return failure(guarded.message);
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return failure(u"Cannot bind rollback to the iPod mount"_s);
    const auto guard = [&] { return checkMount(request).message; };
    const auto reportBackup = [&report](const BackupProgress &p) {
        if (report)
            report(backupJobProgress(p));
    };
    const auto backupPath = QDir(m_paths.backups(m_guid)).filePath(id);
    Result cleaned;
    const auto error = restoreWithPlays(
        out,
        [&] {
            return restoreBackup(backupPath, mount.path(), guard, guard, guard,
                                 request.disk.identitySource == IdentitySource::DeviceFiles,
                                 BackupScope::Database, nullptr, {}, reportBackup);
        },
        [&] {
            cleaned = cleanCreatedMedia(request, mount, out.publicationNotice, report);
            return cleaned.ok() ? QString{} : u"Restore cleanup failed"_s;
        },
        PlayObservationMode::Count);
    if (!cleaned.ok())
        return failure(cleaned.message);
    if (!error.isEmpty())
        return failure(error);
    auto state = m_state.value;
    state.remove(u"PendingPublication"_s);
    const auto saved = m_state.saveDurable(state);
    return saved.ok() ? Result{} : failure(saved.message);
}

Result DeviceWork::rememberIpodName(const QList<DatabasePlaylist> &playlists, WorkResult &out) {
    const auto name = deviceName(playlists);
    if (name.isEmpty())
        return {};
    out.properties.insert(u"IpodName"_s, name);
    if (m_state.value.value(u"IpodName"_s).toString() == name)
        return {};
    auto state = m_state.value;
    state.insert(u"IpodName"_s, name);
    return m_state.save(state);
}

Result DeviceWork::rememberClock(const IpodClockEvidence &evidence, const IpodClockMemory &memory,
                                 WorkResult &out) {
    auto state = m_state.value;
    const auto now = QDateTime::currentDateTime();
    const auto values = clockProperties(judgeIpodClock(evidence, now, memory), now);
    state.insert(u"IpodClockMemory"_s, clockMemoryJson(memory));
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        state.insert(it.key(), QJsonValue::fromVariant(it.value()));
    if (const auto saved = m_state.saveDurable(state); !saved.ok())
        return saved;
    out.properties.insert(values);
    return {};
}

void DeviceWork::refreshClock(WorkResult &out) {
    const auto now = QDateTime::currentDateTime();
    const auto memory =
        observeIpodClock(m_clockRead(m_mount), now,
                         clockMemory(m_state.value.value(u"IpodClockMemory"_s).toObject()));
    const auto values = clockProperties(memory.reading, now);
    auto state = m_state.value;
    state.insert(u"IpodClockMemory"_s, clockMemoryJson(memory));
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        state.insert(it.key(), QJsonValue::fromVariant(it.value()));
    // A read never blocks preparation because saving its last-known display failed.
    if (const auto saved = m_state.save(state); !saved.ok())
        qWarning().noquote() << saved.message;
    out.properties.insert(values);
}

Result DeviceWork::setClock(const DeviceRequest &request, WorkResult &out,
                            const std::atomic_bool &cancel) {
    if (cancel.load())
        return cancelled();
    if (const auto guarded = checkMount(request, true); !guarded.ok())
        return guarded;
    if (!m_identity.hasFireWireGuid())
        return {u"DeviceIdentityMissing"_s, u"Missing or mismatched FireWire GUID"_s};
    const auto clickedAt = QDateTime::currentDateTime();
    const auto result = runClockHelper(m_clockProgram, request.disk.node, m_identity.fireWireGuid);
    if (!result.ok())
        return result;
    const auto evidence = m_clockRead(m_mount);
    auto saved = rememberClock(evidence, rememberIpodClockSet(evidence, clickedAt), out);
    if (!saved.ok())
        saved.message = u"The clock was set, but iPut couldn't save that."_s;
    return saved;
}

Result DeviceWork::backupPublication(const DeviceRequest &request, const MountHandle &mount,
                                     const std::atomic_bool &cancel, const Report &report,
                                     QString &id) {
    const auto root = m_paths.backups(m_guid);
    if (!QDir().mkpath(root))
        return failed(u"Cannot create pre-sync backup directory"_s);
    id = QDateTime::currentDateTimeUtc().toString(u"yyyyMMdd'T'hhmmsszzz"_s);
    BackupState snapshot;
    if (const auto captured = captureBackupState(snapshot); !captured.ok())
        return captured;
    Result checked;
    const auto error = createSmallBackup(
        mount.path(), QDir(root).filePath(id),
        [&] {
            checked = cancel.load() ? cancelled() : checkMount(request);
            return checked.message;
        },
        snapshot,
        [&report](const BackupProgress &p) {
            if (report)
                report(backupJobProgress(p));
        });
    if (!checked.ok())
        return checked;
    if (!error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::BackupFailed, QDir(root).filePath(id));
    if (const auto saved = m_state.saveDurable(beginPublicationJournal(m_state.value, id));
        !saved.ok())
        return saved;
    if (m_staging)
        m_staging->forgetDeviceCatalog();
    return {};
}

Result DeviceWork::preparePublicationIdentity(const DeviceRequest &request,
                                              const MountHandle &mount,
                                              const std::atomic_bool &cancel,
                                              const Report &report) {
    // Preparation and the small backup can take time; recheck at the write gate.
    const auto safety = checkSyncBackup(request, cancel, report);
    if (!safety.ok())
        return safety;
    if (const auto result = cancel.load() ? cancelled() : checkMount(request, true); !result.ok())
        return result;
    if (report)
        report({.phase = BackgroundPhase::PrepareSync});
    const auto error = request.disk.identitySource == IdentitySource::DeviceFiles
                           ? prepareDeviceFileIdentity(mount.path(), m_guid)
                           : writeIdentityFiles(mount.path(), m_raw, m_identity);
    return error.isEmpty()
               ? Result{}
               : deviceFailureResult(error, DeviceFailure::IdentityUnavailable, m_mount);
}

Result DeviceWork::finishPublication() {
    auto state = m_state.value;
    state.remove(u"PendingPublication"_s);
    return m_state.saveDurable(state);
}

Result DeviceWork::commitPublication(const DeviceRequest &request, const MountHandle &mount,
                                     bool finish) {
    if (const auto result = checkMount(request, true); !result.ok())
        return result;
    if (!mount.flush())
        return failed(u"Cannot flush published iPod database"_s);
    return finish ? finishPublication() : Result{};
}

Result DeviceWork::verifyPublication(const DeviceRequest &request, const MountHandle &mount,
                                     qsizetype count) {
    if (const auto result = checkMount(request); !result.ok())
        return result;
    const auto verified = verifyDevice(mount.path(), count);
    if (verified.ok())
        return {};
    QStringList details;
    for (const auto &issue : verified.issues)
        details.append(u"check %1, track %2, %3 %4"_s.arg(int(issue.kind))
                           .arg(issue.dbid)
                           .arg(issue.path, issue.detail));
    return {u"VerifyFailed"_s, details.join(u"; "_s)};
}

Result DeviceWork::renameIpod(const DeviceRequest &request, WorkResult &out,
                              const std::atomic_bool &cancel, const Report &report) {
    const auto name = request.argument.trimmed();
    if (name.isEmpty() || name.contains(u'\0') || !name.isValidUtf16())
        return deviceFailureResult(deviceFailureKey(DeviceFailure::InvalidRequest),
                                   DeviceFailure::InvalidRequest);
    if (const auto recovered = recoverPublication(request, out, report); !recovered.ok())
        return recovered;
    // A name is never a first-sync policy decision, even if it happens to say "sync-now".
    auto publicationRequest = request;
    publicationRequest.argument.clear();
    if (const auto backedUp = requireSyncBackup(publicationRequest, out, cancel, report);
        !backedUp.ok())
        return backedUp.code == u"NeedsFirstSyncChoice"
                   ? Result{backedUp.code, u"Back up this iPod first, then rename it."_s}
                   : backedUp;
    if (const auto guarded = checkMount(request, true); !guarded.ok())
        return guarded;
    if (!m_identity.hasFireWireGuid())
        return {u"DeviceIdentityMissing"_s, u"Missing or mismatched FireWire GUID"_s};
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return {u"NotConnected"_s, u"Cannot bind rename to the iPod mount"_s};
    observeMountedPlays(out);
    GpodDatabase db;
    SyncOperations ops;
    ops.guard = [&] { return cancel.load() ? cancelled() : checkMount(request, true); };
    ops.mountGuard = [&] { return checkMount(request, true); };
    ops.backup = [&] {
        QString id;
        return backupPublication(request, mount, cancel, report, id);
    };
    ops.identity = [&] {
        return preparePublicationIdentity(publicationRequest, mount, cancel, report);
    };
    ops.publishing = [&] {
        return !request.beginSyncPublication || request.beginSyncPublication();
    };
    ops.commitPublication = [&] { return commitPublication(request, mount, false); };
    ops.verify = [&](qsizetype count) {
        if (report)
            report({.phase = BackgroundPhase::VerifyDevice});
        return verifyPublication(request, mount, count);
    };
    auto result = executeRenameIpod(db, mount.path(), m_guid, name, ops);
    if (result.ok()) {
        if (const auto error = db.open(mount.path()); !error.isEmpty())
            result = deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, m_mount);
        else
            result = rememberIpodName(db.playlists(), out);
        db.close();
    }
    if (result.ok() && m_state.value.contains(u"PendingPublication"_s))
        result = finishPublication();
    // A failed replacement retains the durable journal and can roll back. A failed
    // directory flush after replacement does not: keep the verified publication.
    if (!result.ok() && m_state.value.contains(u"PendingPublication"_s)) {
        if (const auto rolledBack = recoverPublication(request, out, report); !rolledBack.ok())
            return rolledBack;
    }
    // Refresh the reading after a failed write/rollback, without changing the pending sync plan.
    if (!result.ok() && checkMount(request).ok() && db.open(mount.path()).isEmpty())
        rememberIpodName(db.playlists(), out);
    return result;
}

Result DeviceWork::sync(const DeviceRequest &request, WorkResult &out,
                        const std::atomic_bool &cancel, const Report &report) {
    report({.phase = BackgroundPhase::PrepareSync});
    if (const auto result = recoverPublication(request, out, report); !result.ok())
        return result;
    if (const auto backedUp = requireSyncBackup(request, out, cancel, report); !backedUp.ok())
        return backedUp;
    if (!m_staging)
        return failed(u"Staging is not ready"_s);
    if (const auto result = checkMount(request, true); !result.ok())
        return result;
    if (!m_identity.hasFireWireGuid())
        return {u"DeviceIdentityMissing"_s, u"Missing or mismatched FireWire GUID"_s};
    const MountHandle mount(m_mount, m_mountId);
    const auto bound = mount.path();
    if (bound.isEmpty())
        return {u"NotConnected"_s, u"Cannot bind sync to the iPod mount"_s};
    if (const auto result = refreshStaleConversions(request, cancel, report); !result.ok())
        return result;
    report({.phase = BackgroundPhase::ReadDevice});
    if (const auto result = plan(request, out, cancel, true, {}, report); !result.ok())
        return result;
    for (const auto &problem : m_plan.problems) {
        if (isBlockingProblem(problem.kind))
            return {u"NoSpace"_s, problem.detail};
    }

    if (!QDir().mkpath(m_paths.cache))
        return failed(u"Cannot create working directory"_s);
    QTemporaryDir work(QDir(m_paths.cache).filePath(u"sync-XXXXXX"_s));
    if (!work.isValid())
        return deviceFailureResult(work.errorString(), DeviceFailure::WriteFailed, work.path());
    auto snapshot = m_snapshot;
    auto planToExecute = m_plan;
    auto needed = planToExecute.adds;
    needed.append(planToExecute.updates.keys());
    if (!m_staging->fillFingerprints(snapshot, needed, deviceMedia(cancel, u"Sync"_s)))
        return cancel.load() ? cancelled()
                             : failed(u"Staging files changed while preparing sync"_s);
    PreparedSync prepared;
    report({.phase = BackgroundPhase::PrepareSync});
    if (const auto result = prepareSyncInputs(
            m_state.value.value(u"StagingPath"_s).toString(), work.path(), planToExecute, snapshot,
            m_previous, m_tracks, cancel, prepared,
            [&report](const ScanProgress &p) {
                report({.current = p.currentItem,
                        .done = p.itemsDone,
                        .total = p.itemsTotal,
                        .phase = BackgroundPhase::PrepareSync});
                return true;
            },
            QDir(m_paths.cache).filePath(u"artwork"_s));
        !result.ok())
        return result;
    const auto &inputs = prepared.inputs;
    GpodDatabase db;
    SyncOperations ops;
    Progress progress;
    quint64 copyBytes = 0;
    for (const auto &input : inputs)
        copyBytes += QFileInfo(input.mediaFile).size();
    ops.playlists = m_playlists;
    ops.previousPlaylists = playlistIds(m_state.value);
    ops.uncertainPlaylists = m_uncertainPlaylists;
    ops.rejectedUpdates = prepared.rejectedUpdates;
    ops.journalPlaylists = [&](const PlaylistIds &ids) {
        const auto next = savePlaylistIds(m_state.value, ids);
        return m_state.value == next ? Result{} : m_state.save(next);
    };
    ops.recordPlaylists = [&](const PlaylistIds &ids) {
        auto next = savePlaylistIds(m_state.value, ids);
        QJsonObject published;
        for (auto it = m_playlists.cbegin(); it != m_playlists.cend(); ++it) {
            if (m_uncertainPlaylists.contains(it.key()))
                continue;
            published.insert(it.key(),
                             orderedTrackIds(playlistTrackIds(it->members, m_previous, snapshot,
                                                              prepared.rejectedUpdates)));
        }
        const auto previous = m_state.value.value(u"SyncedPlaylists"_s).toObject();
        for (const auto &path : m_uncertainPlaylists) {
            if (ids.contains(path) && previous.contains(path))
                published.insert(path, previous.value(path));
        }
        next.insert(u"SyncedPlaylists"_s, published);
        return m_state.save(next);
    };
    ops.mountGuard = [&] { return checkMount(request, true); };
    ops.guard = [&] { return cancel.load() ? cancelled() : ops.mountGuard(); };
    bool publishing = false;
    ops.publishing = [&] {
        if (request.beginSyncPublication && !request.beginSyncPublication())
            return false;
        publishing = true;
        report({.syncPublication = true});
        return true;
    };
    ops.backup = [&]() -> Result {
        QString id;
        if (const auto backedUp = backupPublication(request, mount, cancel, report, id);
            !backedUp.ok())
            return backedUp;
        const auto update = [&, bound](CopyJournalUpdate mode, const QString &path,
                                       const QString &partial = {}, const QByteArray &hash = {}) {
            if (const auto guarded = ops.mountGuard(); !guarded.ok())
                return guarded.message;
            const auto next =
                updatePublicationCopy(m_state.value, mode, retiredRelative(bound, path),
                                      retiredRelative(bound, partial), hash);
            return next ? m_state.saveDurable(*next).code
                        : u"Invalid created media journal update"_s;
        };
        db.setCopyJournal(
            {id,
             [update](const QString &final, const QString &partial, const QByteArray &hash) {
                 return update(CopyJournalUpdate::Intent, final, partial, hash);
             },
             [update](const QString &final) { return update(CopyJournalUpdate::Published, final); },
             [update](const QString &final) {
                 return update(CopyJournalUpdate::RejectedPartial, final);
             },
             {},
             [&report, &progress](quint64 bytes) {
                 progress.bytes += bytes;
                 report(progress);
             }});
        return {};
    };
    ops.identity = [&] { return preparePublicationIdentity(request, mount, cancel, report); };
    ops.journalRetired = [&](const QString &path) -> Result {
        if (path.isEmpty())
            return Result{};
        auto state = m_state.value;
        auto candidates = state.value(u"Retired"_s).toObject();
        const auto relative = retiredRelative(bound, path);
        if (relative.isEmpty())
            return failed(u"Unexpected iPod media path; refusing to mark it for deletion"_s);
        const auto hash = sha256File(path);
        if (hash.isEmpty())
            return failed(u"Cannot fingerprint iPod media for the cleanup journal"_s);
        candidates.insert(relative, QString::fromLatin1(hash.toHex()));
        state.insert(u"Retired"_s, candidates);
        return m_state.saveDurable(state);
    };
    ops.commitPublication = [&]() -> Result { return commitPublication(request, mount); };
    ops.removeFiles = [&](const QSet<QString> &referenced, qsizetype) {
        if (const auto result = ops.mountGuard(); !result.ok())
            return result;
        const auto candidates = m_state.value.value(u"Retired"_s).toObject();
        uint done = 0;
        for (auto it = candidates.begin(); it != candidates.end(); ++it) {
            const auto relative = it.key();
            report({.current = relative,
                    .done = done++,
                    .total = uint(candidates.size()),
                    .phase = BackgroundPhase::CleanDevice});
            if (const auto result = checkMount(request); !result.ok())
                return result;
            const QFileInfo file(QDir(bound).filePath(relative));
            if (retiredRelative(bound, file.filePath()) != relative || file.isSymLink())
                return failed(u"Unsafe retired media path"_s);
            if (!file.exists() || referenced.contains(file.filePath().toCaseFolded()))
                continue;
            if (file.canonicalFilePath() !=
                    QDir(QFileInfo(bound).canonicalFilePath()).filePath(relative) ||
                !file.isFile())
                return failed(u"Unsafe retired media path"_s);
            const auto hash = sha256File(file.filePath());
            if (hash.isEmpty())
                return failed(u"Cannot check retired media before deletion: "_s + relative);
            if (QString::fromLatin1(hash.toHex()) != it.value().toString())
                continue; // Another writer reused the path; this is not our retired file.
            if (const auto result = checkMount(request); !result.ok())
                return result;
            if (!QFile::remove(file.filePath()))
                return failed(u"Cannot remove retired media: "_s + relative);
        }
        return Result{};
    };
    ops.verify = [&](qsizetype count) { return verifyPublication(request, mount, count); };
    ops.record = [&](const LastSyncRecord &record) {
        if (const auto result = checkMount(request); !result.ok())
            return result;
        if (!mount.flush())
            return failed(u"Cannot flush iPod writes"_s);
        QString error;
        if (!m_staging->writeLastSync(record, &error, m_observedMounts))
            return failed(error);
        m_previous = record;
        out.undoExpired = true;
        auto state = m_state.value;
        state.remove(u"Retired"_s);
        state.insert(u"LastSync"_s, QString::number(QDateTime::currentSecsSinceEpoch()));
        return m_state.save(state);
    };
    quint64 writeBytes = 0;
    qint64 writeNs = 0;
    QElapsedTimer writeTimer;
    QMap<QString, QVariantMap> progressRows;
    for (const auto &row : std::as_const(out.tracks))
        progressRows.insert(row.value(u"id"_s).toString(), row);
    ops.progress = [&](uint step) { progress.fraction = double(step) / 7.0; };
    ops.activity = [&](SyncActivity activity, uint done, uint total, const QString &current) {
        using enum BackgroundPhase;
        BackgroundPhase phase = None;
        switch (activity) {
        case SyncActivity::CopyMedia:
            phase = CopyDevice;
            break;
        case SyncActivity::EditDatabase:
            phase = EditDevice;
            break;
        case SyncActivity::PublishDatabase:
            phase = PublishDevice;
            break;
        case SyncActivity::VerifyDatabase:
            phase = VerifyDevice;
            break;
        case SyncActivity::Clean:
            phase = CleanDevice;
            break;
        case SyncActivity::Record:
            phase = RecordSync;
            break;
        }
        progress.phase = phase;
        progress.done = done;
        progress.total = total;
        progress.current = current;
        progress.totalBytes = phase == CopyDevice ? copyBytes : 0;
        progress.bytes = 0;
        report(progress);
    };
    ops.copyProgress = [&](const QString &path, CopyEvent event) {
        if (event == CopyEvent::Copying) {
            writeTimer.start();
        } else if (writeTimer.isValid()) {
            writeNs += writeTimer.nsecsElapsed();
            writeBytes += snapshot.value(path).sizeBytes;
            writeTimer.invalidate();
        }
        applyCopyProgress(progress, path, event, progressRows.value(path),
                          inputs.value(path).tags.title);
        report(progress);
    };
    const auto result =
        executeSync(db, bound, m_guid, planToExecute, snapshot, m_previous, inputs, ops);
    if (result.ok())
        rememberRate(u"WriteBytesPerSecond"_s,
                     measuredRate(writeBytes, std::chrono::nanoseconds(writeNs)));
    if (!result.ok() && m_state.value.contains(u"PendingPublication"_s)) {
        if (const auto rolledBack = recoverPublication(request, out, report); !rolledBack.ok())
            return rolledBack;
    }
    if (!publishing)
        return result;
    // A database write can change the device even when it returns an error.
    WorkResult fresh;
    const std::atomic_bool refreshCancel{false};
    report({.phase = BackgroundPhase::UpdateStaging});
    const auto refreshed = plan(request, fresh, refreshCancel, false, {}, report);
    out.playsChanged |= fresh.playsChanged;
    out.databaseReadable = fresh.databaseReadable;
    if (fresh.problems.plan)
        out.problems.plan = std::move(fresh.problems.plan);
    if (fresh.problems.staging)
        out.problems.staging = std::move(fresh.problems.staging);
    out.stagingChanged = true;
    if (refreshed.ok()) {
        out.tracks = std::move(fresh.tracks);
        out.playlists = std::move(fresh.playlists);
        out.stagingStamp = std::move(fresh.stagingStamp);
        out.properties = std::move(fresh.properties);
        out.summaryRemovals = fresh.summaryRemovals;
        out.firstSyncEstimate = fresh.firstSyncEstimate;
    } else {
        out.tracks.clear();
        out.playlists.clear();
        out.stagingStamp.clear();
        out.properties = {
            {u"PendingAdds"_s, 0u}, {u"PendingUpdates"_s, 0u}, {u"PendingRemoves"_s, 0u}};
        qWarning().noquote() << refreshed.message;
    }
    if (result.ok() && refreshed.ok() && !prepared.skips.isEmpty()) {
        out.syncSkips = prepared.skips;
        return outcomeResult(prepared.skips, u"DeviceAdmissionSkipped"_s, 1,
                             OutcomeDetailDestination::Message);
    }
    return result.ok() ? refreshed : result;
}

Result DeviceWork::beginRestore(const DeviceRequest &request, const std::atomic_bool &cancel,
                                BackupScope scope) {
    if (cancel.load())
        return cancelled();
    if (const auto result = checkMount(request, true); !result.ok())
        return result;
    // Once a restore starts replacing device files, let it publish and flush its journal.
    if (cancel.load() || (request.beginRestorePublication && !request.beginRestorePublication()))
        return cancelled();
    auto state = m_state.value;
    if (stateRecovered(state))
        clearRecoveredJournals(state);
    state.insert(u"PendingRestore"_s, QJsonObject{{u"backup"_s, request.argument},
                                                  {u"scope"_s, backupScopeName(scope)}});
    return m_state.saveDurable(state);
}

Result DeviceWork::applyRestoreRecords(const std::optional<BackupState> &snapshot) {
    const BackupState records = snapshot.value_or(BackupState{});
    const auto path = m_state.value.value(u"StagingPath"_s).toString();
    if (!path.isEmpty()) {
        StagingFolder store(path);
        auto &staging = m_staging ? *m_staging : store;
        QString error;
        const auto device = staging.readDevice(&error);
        if (!device)
            return failed(error);
        if (device->guid != m_guid)
            return failed(u"Staging belongs to another iPod"_s);
        if (!staging.replaceLastSync(records.lastSync, records.mounts, &error))
            return failed(error);
    } else if (!records.lastSync.isEmpty() || !records.mounts.isEmpty()) {
        return failed(u"Staging is not ready"_s);
    }
    auto state = m_state.value;
    if (!stateRecovered(state))
        state.remove(u"Retired"_s);
    for (const auto &key : restoreStateKeys) {
        if (records.deviceState.contains(key))
            state.insert(key, records.deviceState.value(key));
        else
            state.remove(key);
    }
    return m_state.saveDurable(state);
}

Result restoreJournalRemovalResult(const DurableSaveResult &saved, const QString &stateFile) {
    if (saved.failure != DurableSaveFailure::Flush)
        return saved;
    qWarning().noquote() << stateFile << saved.message;
    return {
        {},
        u" iPut could not confirm the last save to disk; it will check again when the iPod reconnects."_s};
}

Result DeviceWork::completeRestoreJournal(const DeviceRequest &request, const MountHandle &mount,
                                          const std::optional<BackupState> &snapshot,
                                          WorkResult &out, const Report &report) {
    if (const auto guarded = checkMount(request); !guarded.ok())
        return guarded;
    if (const auto applied = applyRestoreRecords(snapshot); !applied.ok())
        return applied;
    out.undoExpired = true;
    if (const auto cleaned = cleanCreatedMedia(request, mount, out.publicationNotice, report);
        !cleaned.ok())
        return cleaned;
    auto state = m_state.value;
    state.remove(u"PendingPublication"_s);
    state.remove(u"PendingRestore"_s);
    return restoreJournalRemovalResult(m_state.saveDurable(state), m_paths.deviceState(m_guid));
}

Result DeviceWork::resumeRestore(const DeviceRequest &request, WorkResult &out,
                                 const std::atomic_bool &cancel, const Report &report) {
    const auto marker = m_state.value.value(u"PendingRestore"_s).toObject();
    const auto id = marker.value(u"backup"_s).toString();
    const auto cannotResume = [&](const QString &error) {
        return deviceFailureResult(error, DeviceFailure::RestoreFailed, id);
    };
    if (!validBackupId(id))
        return cannotResume(u"Invalid backup ID"_s);
    if (!m_identity.hasFireWireGuid())
        return {u"DeviceIdentityMissing"_s, u"Cannot verify the connected device's identity"_s};
    if (const auto checked = checkMount(request, true); !checked.ok())
        return checked;
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return {u"NotConnected"_s, u"Cannot bind restore to the iPod mount"_s};
    std::optional<BackupState> snapshot;
    BackupScope scope;
    const auto error = verifyBackup(
        QDir(m_paths.backups(m_guid)).filePath(id),
        [&] { return cancel.load() ? cancelled().message : QString{}; }, &scope, &snapshot,
        [&report](const BackupProgress &p) { report(backupJobProgress(p)); });
    if (!error.isEmpty())
        return cancel.load() ? cancelled() : cannotResume(error);
    if (backupScopeName(scope) != marker.value(u"scope"_s).toString())
        return cannotResume(u"Backup scope changed"_s);
    out.databaseReadable = true;
    report({.phase = BackgroundPhase::FinishRestore});
    return completeRestoreJournal(request, mount, snapshot, out, report);
}

Result DeviceWork::restore(const DeviceRequest &request, WorkResult &out,
                           const std::atomic_bool &cancel, const Report &report) {
    const auto reportBackup = [&report](const BackupProgress &p) { report(backupJobProgress(p)); };
    if (verifiedRestorePending(m_state.value)) {
        const auto pendingId = trustedPendingRestore(m_state.value)->value(u"backup"_s).toString();
        const auto resumed = resumeRestore(request, out, cancel, report);
        if (!resumed.ok() || request.argument == pendingId)
            return resumed;
    }
    if (!validBackupId(request.argument))
        return {u"InvalidArgument"_s, u"Invalid backup ID"_s};
    if (!m_identity.hasFireWireGuid())
        return {u"DeviceIdentityMissing"_s, u"Cannot verify the connected device's identity"_s};
    const auto path = QDir(m_paths.backups(m_guid)).filePath(request.argument);
    if (!QFileInfo(path).isDir() || QFileInfo(path).isSymLink())
        return {u"NotFound"_s, u"Backup not found"_s};
    const auto checkCancellation = [&] { return cancel.load() ? cancelled().message : QString(); };
    BackupScope scope;
    if (const auto verified = verifyBackup(path, checkCancellation, &scope, nullptr, reportBackup);
        !verified.isEmpty())
        return cancel.load()
                   ? cancelled()
                   : deviceFailureResult(verified, DeviceFailure::VerificationFailed, path);
    const auto pending = trustedPendingRestore(m_state.value);
    if (pending && scope == BackupScope::Database &&
        pending->value(u"scope"_s).toString() != u"database"_s)
        return failed(u"A full restore did not finish. Restore a full backup to finish it."_s);
    if (const auto result = checkMount(request, true); !result.ok())
        return result;
    const MountHandle mount(m_mount, m_mountId);
    if (mount.path().isEmpty())
        return {u"NotConnected"_s, u"Cannot bind restore to the iPod mount"_s};
    report({.phase = BackgroundPhase::CheckRestore});
    if (scope == BackupScope::Database) {
        if (const auto dependencies = databaseBackupMediaError(path, mount.path());
            !dependencies.isEmpty())
            return failed(dependencies);
    }
    // The restore overwrites the iPod, so its safety backup trusts no earlier read.
    if (const auto secured =
            backup(request, cancel, false, nullptr, reportBackup, BackupMedia::DeviceOnly);
        !secured.ok())
        return secured;
    const bool fromFiles = request.disk.identitySource == IdentitySource::DeviceFiles;
    if (fromFiles) {
        const auto capture = readDeviceFileIdentity(mount.path(), m_guid);
        if (!capture.error.isEmpty())
            return deviceFailureResult(capture.error, DeviceFailure::IdentityUnavailable, m_mount);
    }
    Result checked;
    const auto guard = [&] {
        checked = checkMount(request);
        return checked.message;
    };
    std::optional<BackupState> snapshot;
    const auto error = restoreWithPlays(
        out,
        [&] {
            return restoreBackup(
                path, mount.path(), guard,
                [&] {
                    checked = beginRestore(request, cancel, scope);
                    return checked.message;
                },
                [&] {
                    checked = cancel.load() ? cancelled() : checkMount(request);
                    return checked.message;
                },
                fromFiles, scope, &snapshot, {}, reportBackup);
        },
        [&] {
            if (!checked.ok())
                return u"Restore guard failed"_s;
            checked = checkMount(request);
            if (checked.ok() && !mount.flush())
                checked = failed(u"Cannot flush restored filesystem"_s);
            if (checked.ok())
                checked = checkMount(request);
            return checked.ok() ? QString{} : u"Restore guard failed"_s;
        });
    if (!checked.ok())
        return checked;
    if (!error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::RestoreFailed, path);
    auto state = m_state.value;
    auto marker = state.value(u"PendingRestore"_s).toObject();
    marker.insert(u"verified"_s, true);
    state.insert(u"PendingRestore"_s, marker);
    if (const auto marked = m_state.saveDurable(state); !marked.ok())
        return marked;
    out.databaseReadable = true;
    return completeRestoreJournal(request, mount, snapshot, out, report);
}

Progress backupJobProgress(const BackupProgress &backup) {
    Progress result{QFileInfo(backup.currentItem).fileName(), backup.itemsDone, backup.itemsTotal,
                    backup.bytesDone, backup.bytesTotal};
    if (backup.phase == u"copy"_s)
        result.phase = BackgroundPhase::CopyBackup;
    else if (backup.phase == u"verify"_s)
        result.phase = BackgroundPhase::VerifyBackup;
    else if (backup.phase == u"list"_s)
        result.phase = BackgroundPhase::ListBackupFiles;
    else if (backup.phase == u"inspect-source"_s)
        result.phase = BackgroundPhase::InspectBackupSource;
    else if (backup.phase == u"find-base"_s)
        result.phase = BackgroundPhase::FindBackupBase;
    else if (backup.phase == u"compare-base"_s)
        result.phase = BackgroundPhase::CompareBackupBase;
    else if (backup.phase == u"publish"_s)
        result.phase = BackgroundPhase::PublishBackup;
    else if (backup.phase == u"check-restore"_s)
        result.phase = BackgroundPhase::CheckRestore;
    else if (backup.phase == u"copy-restore"_s)
        result.phase = BackgroundPhase::CopyRestore;
    else if (backup.phase == u"clean-restore"_s)
        result.phase = BackgroundPhase::CleanRestore;
    else if (backup.phase == u"finish-restore"_s)
        result.phase = BackgroundPhase::FinishRestore;
    result.bytesRead = backup.bytesRead;
    result.backupLeft = backup.left;
    if (result.phase != BackgroundPhase::VerifyBackup && backup.bytesTotal)
        result.fraction = double(backup.bytesDone) / backup.bytesTotal;
    return result;
}

Progress stagingJobProgress(const ScanProgress &scan) {
    Progress result{scan.currentItem, scan.itemsDone, scan.itemsTotal};
    result.phase = BackgroundPhase::ScanStaging;
    result.bytes = result.bytesRead = scan.bytesRead;
    return result;
}

Progress initialBackgroundProgress(Operation operation) {
    Progress result;
    if (operation == Operation::Prepare)
        result.phase = BackgroundPhase::Mount;
    else if (operation == Operation::Backup)
        result.phase = BackgroundPhase::ListBackupFiles;
    else if (operation == Operation::Refresh)
        result.phase = BackgroundPhase::ScanStaging;
    else if (operation == Operation::CleanUp)
        result.phase = BackgroundPhase::FixMetadata;
    else if (operation == Operation::Edit || operation == Operation::SavePlaylist ||
             operation == Operation::RenameIpod)
        result.phase = BackgroundPhase::SaveChanges;
    else if (operation == Operation::Save)
        result.phase = BackgroundPhase::SaveToLibrary;
    return result;
}

WorkResult checkDeviceSession(const Disk &disk, const Attachment &live, bool checkGui) {
    WorkResult out;
    out.active = attachmentPresent(disk, live) && activeSeat(disk);
    out.graphical = checkGui && out.active && graphicalSessionActive();
    if (out.active && !attachmentPresent(disk, live))
        return {};
    return out;
}

std::optional<JobSkipUpdate> jobSkipUpdate(Operation operation, const WorkResult &out) {
    const auto update = [](const core::ItemOutcomes &skips, const QString &code) {
        return JobSkipUpdate{code, outcomeRows(skips, code)};
    };
    switch (operation) {
    case Operation::Stage:
    case Operation::StagePaths:
        return update(out.stageSkips, u"StageSkipped"_s);
    case Operation::Save:
        return update(out.saveSkips, u"SaveSkipped"_s);
    case Operation::Sync:
        return update(out.syncSkips, u"DeviceAdmissionSkipped"_s);
    default:
        return std::nullopt;
    }
}

QStringList skippedDevicePaths(const WorkResult &out) {
    QStringList paths;
    for (const auto *skips : {&out.imports, &out.stageSkips, &out.saveSkips, &out.syncSkips}) {
        for (const auto &item : skips->skipped)
            paths.append(item.path);
    }
    return paths;
}

static void appendStageSaveOutcomes(WorkResult &out, const ItemOutcomes &skips,
                                    const QString &code) {
    if (skips.isEmpty())
        return;
    const auto details =
        outcomeResult(skips, code, out.processedCount, OutcomeDetailDestination::Message);
    if (out.result.ok()) {
        out.result = details;
        return;
    }
    if (!out.result.message.isEmpty())
        out.result.message += u'\n';
    out.result.message += details.message;
    out.result.skippedCount += details.skippedCount;
}

WorkResult DeviceWork::run(const DeviceRequest &request, const std::atomic_bool &cancel,
                           const Report &report) {
    WorkResult out;
    const auto op = request.operation;
    out.explicitPrepare =
        op == Operation::Prepare &&
        (request.argument == explicitPrepareArgument || request.argument == fullPrepareArgument);
    if (op == Operation::CheckSession)
        return checkDeviceSession(request.disk, request.live, request.argument == u"graphical"_s);
    if (op == Operation::Eject) {
        if (report)
            report({.phase = BackgroundPhase::Eject});
        if (cancel.load()) {
            out.result = cancelled();
        } else {
            const auto ejected =
                ejectDevice(request.disk, request.live,
                            [&](uint done, uint total, const QString &item, bool poweringOff) {
                                if (report)
                                    report({.current = item,
                                            .done = done,
                                            .total = total,
                                            .phase = poweringOff ? BackgroundPhase::PowerOffDevice
                                                                 : BackgroundPhase::Eject});
                            });
            out.result = ejected.result;
            out.ejectOutcome = ejected.outcome;
        }
        out.sameMountAfterEject = !out.result.ok() && checkMount(request).ok();
        return out;
    }
    if (cancel.load()) {
        out.result = cancelled();
        return out;
    }
    if (const auto result = m_state.load(); !result.ok()) {
        m_verifiedInitial.clear();
        out.properties.insert(u"HasInitialBackup"_s, false);
        out.result = result;
        return out;
    }
    if (const auto migration = migrateEditedLibraryLinks(
            m_state, LibraryIndex(m_paths.library(), {}, {}, true), m_paths, out);
        !migration.ok()) {
        out.result = migration;
        return out;
    }
    const auto recoveryCheckFailed = [&] {
        return request.live && m_failedRecoveryAttachment.lock() == request.live;
    };
    if (cancel.load())
        out.result = cancelled();
    else if (stateRecovered(m_state.value) &&
             (op == Operation::Sync || op == Operation::RenameIpod || op == Operation::SetClock ||
              (op == Operation::Restore && !recoveryCheckFailed())))
        out.result = failed(u"Prepare must check the iPod after its records were recovered"_s);
    else if (op == Operation::Prepare) {
        ConnectTiming timing(m_guid);
        out.result = prepare(request, out, cancel, timing.observe(report));
    } else if (op == Operation::FinishSetup) {
        out.result = finishSetup(request, out, cancel, report);
    } else if (op == Operation::Backup) {
        out.firstConnect = m_state.value.value(u"InitialBackup"_s).toString().isEmpty();
        ConnectTiming timing(m_guid); // The first connection's backup is a job of its own.
        out.result = fullBackup(request, cancel, timing.observe(report));
    } else if (op == Operation::Restore) {
        out.result = restore(request, out, cancel, report);
        out.undoExpired = out.result.ok();
        if (out.result.ok()) {
            const auto staging = ensureStaging(request);
            if (!staging.ok()) {
                const auto message =
                    u"Restored. iPut could not open the iPod folder: %1"_s.arg(staging.message);
                out.result.message.prepend(message);
                ItemOutcomes stagingProblems;
                stagingProblems.skip({}, m_state.value.value(u"StagingPath"_s).toString(), {},
                                     message);
                out.problems.staging = outcomeRows(stagingProblems, u"UnreadableStagingItem"_s);
            } else {
                const std::atomic_bool refreshCancel{false};
                const auto refreshed = plan(request, out, refreshCancel, true, {}, report);
                if (!refreshed.ok())
                    qWarning().noquote() << refreshed.message;
            }
        } else if (checkMount(request).ok()) {
            GpodDatabase verify;
            out.databaseReadable = verify.open(m_mount).isEmpty();
        }
    } else if (op == Operation::Sync)
        out.result = sync(request, out, cancel, report);
    else if (op == Operation::RenameIpod)
        out.result = renameIpod(request, out, cancel, report);
    else if (op == Operation::SetClock)
        out.result = setClock(request, out, cancel);
    else if (op == Operation::GetPlaylist) {
        out.result = ensureStaging(request);
        if (out.result.ok()) {
            QString error;
            const auto doc = m_staging->getPlaylist(request.ids.value(0), &error);
            if (doc)
                out.playlist = {{u"id"_s, doc->id},
                                {u"name"_s, doc->name},
                                {u"revision"_s, doc->revision},
                                {u"entries"_s, doc->entries}};
            else {
                qWarning().noquote() << "Playlist read:" << error;
                out.result = failed(error);
            }
        }
    } else if (op != Operation::Backups)
        out.result = local(request, out, cancel, report);
    if ((op == Operation::Sync || op == Operation::RenameIpod ||
         (op == Operation::FinishSetup && out.result.ok()) ||
         (op == Operation::Restore && !out.properties.contains(u"ClockState"_s))) &&
        checkMount(request).ok())
        refreshClock(out);
    for (const auto &key : {u"ModelNumber"_s, u"ModelName"_s, u"Serial"_s, u"StagingPath"_s,
                            u"IpodName"_s, u"ClockState"_s, u"ClockText"_s, u"ClockSeenText"_s}) {
        if (!out.properties.contains(key))
            out.properties.insert(key, m_state.value.value(key).toString());
    }
    for (const auto &key : {u"CapacityBytes"_s, u"FreeBytes"_s, u"MusicBytes"_s, u"VideoBytes"_s})
        out.properties.insert(key, m_state.value.value(key).toString().toULongLong());
    out.properties.insert(u"LastSync"_s,
                          m_state.value.value(u"LastSync"_s).toString().toLongLong());
    const auto initial = m_state.value.value(u"InitialBackup"_s).toString();
    out.importComplete = m_state.value.value(u"InitialImport"_s).toBool();
    out.initialBackupSkipped =
        out.initialBackupSkipped || m_state.value.value(u"InitialBackupSkipped"_s).toBool();
    out.rememberedFirstSync =
        parseFirstSyncDecision(m_state.value.value(u"FirstSyncDecision"_s).toString());
    if (op == Operation::Prepare || op == Operation::Sync || op == Operation::RenameIpod ||
        op == Operation::Backup || op == Operation::FinishSetup) {
        out.properties.insert(u"HasInitialBackup"_s,
                              hasVerifiedInitialBackup(initial, m_verifiedInitial));
    }
    if (op == Operation::Backups)
        out.backups = listBackups(m_paths.backups(m_guid));
    if (!out.stageSkips.isEmpty())
        appendStageSaveOutcomes(out, out.stageSkips, u"StageSkipped"_s);
    else if (!out.saveSkips.isEmpty())
        appendStageSaveOutcomes(out, out.saveSkips, u"SaveSkipped"_s);
    // Problems rows let the job's notice show exactly the files it skipped.
    out.problems.jobSkips = jobSkipUpdate(op, out);
    out.requiresRestore = out.requiresRestore || trustedRestoreRequired(m_state.value);
    out.recoveredStateCheckFailed = stateRecovered(m_state.value) && recoveryCheckFailed();
    if (!stateRecovered(m_state.value))
        m_failedRecoveryAttachment.reset();
    out.problems.stateRecovery = stateRecoveryRows(m_state.value);
    if (!out.publicationNotice.isEmpty()) {
        if (!out.result.message.isEmpty())
            out.result.message += u'\n';
        out.result.message += out.publicationNotice;
    }
    return out;
}

} // namespace iput::daemon
