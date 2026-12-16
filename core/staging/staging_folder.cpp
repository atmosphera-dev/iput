// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/staging_folder.h"
#include "library/local_scan.h"
#include "library/sqlite_store.h"
#include "media/artwork.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/frame_art.h"
#include "media/music_video.h"
#include "media/primary_stream.h"
#include "media/probe.h"
#include "staging/media_kind.h"
#include "staging/staging_path.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <utility>

namespace iput::core {
namespace {

using detail::SqliteStore;
using namespace Qt::StringLiterals;

constexpr auto stateSchema = "CREATE TABLE IF NOT EXISTS last_sync (path TEXT PRIMARY KEY, "
                             "dbid TEXT NOT NULL, fingerprint BLOB NOT NULL)";

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

void clearError(QString *error) {
    if (error)
        error->clear();
}

QString absolute(const QString &path) {
    return path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool safeDirectory(const QString &root, const QString &relative, bool create) {
    if (root.isEmpty() || root.contains(u'\0') || !QFileInfo(root).isDir() ||
        QFileInfo(root).isSymLink())
        return false;
    QDir dir(root);
    for (const auto &part : relative.split(u'/', Qt::SkipEmptyParts)) {
        if (part == u"."_s || part == u".."_s || part.contains(u'\0'))
            return false;
        const auto path = dir.filePath(part);
        const QFileInfo info(path);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return false;
        if (!info.exists() && (!create || !dir.mkdir(part)))
            return false;
        dir.setPath(path);
    }
    return true;
}

QString parentPart(const QString &relative) {
    return relative.left(relative.lastIndexOf(u'/'));
}

QString existingMedia(const QString &root, const QString &relative, QString *error) {
    const QFileInfo info(QDir(root).filePath(relative));
    if (mediaKindForStagingPath(relative) && safeDirectory(root, parentPart(relative), false) &&
        info.isFile() && !info.isSymLink())
        return info.absoluteFilePath();
    fail(error, u"Not a regular file inside a staging media folder"_s);
    return {};
}

QString existingItem(const QString &root, const QString &relative, QString *error) {
    if (!isStagingPlaylistPath(relative))
        return existingMedia(root, relative, error);
    const QFileInfo info(QDir(root).filePath(relative));
    if (safeDirectory(root, parentPart(relative), false) && info.isFile() && !info.isSymLink())
        return info.absoluteFilePath();
    fail(error, u"Not a regular staging playlist"_s);
    return {};
}

QString statePath(const QString &root) {
    return QDir(root).filePath(u".iput/state.db"_s);
}

QString devicePath(const QString &root) {
    return QDir(root).filePath(u".iput/device.json"_s);
}

QString mediaProblem(const ProbeResult &probe, MediaKind kind) {
    if ((kind == MediaKind::Music && probe.container != Container::Mp3) ||
        (kind == MediaKind::MusicVideo && probe.container != Container::Mp4))
        return kind == MediaKind::Music ? u"Music requires MP3 audio"_s
                                        : u"Music Videos require Classic-compatible MP4"_s;
    const auto compatibility = ipodCompatibility(probe);
    if (compatibility.status != CompatibilityStatus::Ready)
        return compatibility.reason;
    if (kind == MediaKind::MusicVideo && !isClassicVideoDerivative(probe))
        return u"Video needs baked rotation, square pixels and a legacy fast-start MP4 layout"_s;
    return {};
}

bool sidecarOrPlaylist(const QFileInfo &info) {
    const auto ext = info.suffix().toLower();
    return detail::isPlaylist(info) || ext == u"jpg"_s || ext == u"jpeg"_s || ext == u"png"_s ||
           ext == u"txt"_s || ext == u"nfo"_s || ext == u"srt"_s;
}

TrackTags normalizedTags(TrackTags tags, const QString &path, MediaKind kind) {
    tags.kind = kind;
    if (tags.title.isEmpty())
        tags.title = QFileInfo(path).completeBaseName();
    if (kind == MediaKind::MusicVideo)
        return applyMusicVideoRules(tags);
    return tags;
}

std::optional<QString> targetFor(const QString &root, const TrackTags &tags, bool library,
                                 QString *error, const QString &reuseSource = {},
                                 bool *reused = nullptr) {
    const auto files = detail::listLocalFiles(root);
    if (!files) {
        fail(error, u"Cannot list destination folder"_s);
        return std::nullopt;
    }
    TrackTags naming = tags;
    if (library)
        naming.albumArtist = naming.artist;
    const auto typed = stagingPathFor(naming, tags.kind);
    if (typed.isEmpty()) {
        fail(error, u"Unsupported staging media kind"_s);
        return std::nullopt;
    }
    const auto prefix = typed.left(typed.indexOf(u'/') + 1);
    QSet<QString> occupied;
    const QDir dir(root);
    for (const auto &file : *files) {
        const auto relative = dir.relativeFilePath(file);
        occupied.insert(library ? prefix + relative : relative);
    }
    if (!reuseSource.isEmpty()) {
        // Recover an already published copy in the tag-derived directory, even if
        // a collision forced a numeric suffix, or after moving it within that folder.
        const auto fingerprint = sha256File(reuseSource);
        if (fingerprint.isEmpty()) {
            fail(error, u"Cannot fingerprint staging file"_s);
            return std::nullopt;
        }
        const QFileInfo intended(dir.filePath(typed.mid(prefix.size())));
        const auto size = QFileInfo(reuseSource).size();
        for (const auto &file : *files) {
            const QFileInfo candidate(file);
            const auto relative = dir.relativeFilePath(file);
            if (candidate.path() == intended.path() && candidate.suffix() == intended.suffix() &&
                safeDirectory(root, parentPart(relative), false) && candidate.isFile() &&
                !candidate.isSymLink() && candidate.size() == size &&
                sha256File(file) == fingerprint) {
                if (reused)
                    *reused = true;
                return relative;
            }
        }
    }
    const auto candidate = stagingPathFor(naming, tags.kind, occupied);
    const auto relative = library ? candidate.mid(prefix.size()) : candidate;
    if (!safeDirectory(root, parentPart(relative), true)) {
        fail(error, u"Cannot create a safe destination directory"_s);
        return std::nullopt;
    }
    return relative;
}

QByteArray chooseCover(const ProbeResult &probe, MediaKind kind, const QString &workDir,
                       const LibraryReaders &readers) {
    const auto embedded = readers.tags(probe.inputPath, probe.container);
    const auto cover =
        readArtworkCover(probe.inputPath, kind, embedded ? embedded->cover : QByteArray());
    if (!cover.isEmpty())
        return cover;
    if (kind == MediaKind::MusicVideo) {
        const auto frame = extractFrameArt(probe, workDir);
        if (frame)
            return frame->jpeg;
    }
    return {};
}

bool isCancelled(const StageOptions &options) {
    return options.conversion.cancel && options.conversion.cancel->load();
}

bool convertToWork(const ProbeResult &probe, const QByteArray &hash, const QString &workPath,
                   const StageOptions &options, QString *error) {
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    if (!video)
        return fail(error, u"No primary video stream"_s);
    const auto framing = chooseFraming(*video, options.framing);
    const auto cacheBase = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (options.cacheDirectory.isEmpty() && cacheBase.isEmpty())
        return fail(error, u"No writable cache directory configured"_s);
    const auto cache = options.cacheDirectory.isEmpty()
                           ? QDir(cacheBase).absoluteFilePath(u"iput/converted"_s)
                           : absolute(options.cacheDirectory);
    if (!QDir().mkpath(cache))
        return fail(error, u"Cannot create conversion cache"_s);
    QString diagnosis;
    const auto candidates =
        encoderCandidates(!isCancelled(options) && probeVaapi(options.conversion.renderNode));
    for (const auto encoder : candidates) {
        if (isCancelled(options))
            return fail(error, u"Conversion cancelled"_s);
        const auto key = cacheKey(hash, conversionRecipeId(framing, encoder));
        const auto cached = QDir(cache).filePath(key + u".m4v"_s);
        if (!QFileInfo(cached).isSymLink() && isClassicVideoDerivative(runProbe(cached))) {
            return reflinkOrCopy(cached, workPath) != CopyResult::Failed ||
                   fail(error, u"Cannot copy conversion from cache"_s);
        }
        QTemporaryDir pending(QDir(cache).filePath(u".iput-cache-XXXXXX"_s));
        if (!pending.isValid())
            return fail(error, pending.errorString());
        const auto output = pending.filePath(u"media.m4v"_s);
        const auto result =
            runConversionWithEncoder(probe, framing, output, encoder, options.conversion);
        if (result.cancelled)
            return fail(error, result.error);
        if (!result.ok) {
            diagnosis = result.error;
            continue;
        }
        if (sha256File(probe.inputPath) != hash || isCancelled(options))
            return fail(error, u"Conversion cancelled or source changed"_s);
        // If another job won the race or a cache entry is stale, use our verified output.
        const auto &copyFrom = renameNewFile(output, cached) ? cached : output;
        return reflinkOrCopy(copyFrom, workPath) != CopyResult::Failed ||
               fail(error, u"Cannot copy conversion from cache"_s);
    }
    return fail(error, diagnosis.isEmpty() ? u"Cannot prepare converted video"_s : diagnosis);
}

bool writeAndVerify(const QString &path, const TrackTags &tags, const QByteArray &cover,
                    const StagingMedia &media, QString *error) {
    if (!media.write(path, tags, cover))
        return fail(error, u"Cannot write staging tags and artwork"_s);
    auto verified = media.readers.probe(path);
    verified.inputPath = path;
    const auto problem = mediaProblem(verified, tags.kind);
    if (!problem.isEmpty())
        return fail(error, problem);
    const auto read = media.readers.tags(path, verified.container);
    return (read && tagsMatch(read->tags, tags) && (cover.isEmpty() || read->cover == cover) &&
            (tags.kind != MediaKind::MusicVideo || read->mp4MediaType == 6)) ||
           fail(error, u"Staging tags or artwork did not survive read-back"_s);
}

bool cleanTrashInfo(const QString &trashPath) {
    const QFileInfo info(trashPath);
    auto dir = info.absoluteDir();
    if (dir.dirName() != u"files"_s || !dir.cdUp())
        return false;
    const auto infoPath = dir.filePath(u"info/"_s + info.fileName() + u".trashinfo"_s);
    return !QFileInfo::exists(infoPath) || QFile::remove(infoPath);
}

} // namespace

StageAction decideStagingAction(const ProbeResult &probe, MediaKind kind) {
    if (probe.durationMs <= 0 || probe.sizeBytes <= 0)
        return StageAction::Reject;
    if (mediaProblem(probe, kind).isEmpty())
        return StageAction::Copy;
    if (kind == MediaKind::MusicVideo && selectPrimaryStream(probe, StreamType::Audio) &&
        selectPrimaryStream(probe, StreamType::Video) && probe.ordinaryUnencryptedMp4 != false)
        return StageAction::Convert;
    return StageAction::Reject;
}

QString conversionRecipeId(Framing framing, VideoEncoder encoder) {
    return u"classic-h264-v1/"_s + (framing == Framing::Crop ? u"crop/"_s : u"pad/"_s) +
           (encoder == VideoEncoder::Vaapi ? u"h264_vaapi"_s : u"libx264"_s);
}

StagingFolder::StagingFolder(const QString &root, StagingMedia media)
    : m_root(absolute(root)), m_media(std::move(media)) {
    if (!m_media.readers.probe)
        m_media.readers.probe = [](const QString &p) { return runProbe(p); };
    if (!m_media.readers.tags)
        m_media.readers.tags = readTags;
    if (!m_media.write)
        m_media.write = writeTags;
}

bool StagingFolder::initialize(const StagingDevice &device, QString *error) const {
    clearError(error);
    if (device.guid.isEmpty() || m_root.isEmpty() || m_root.contains(u'\0') ||
        !QDir().mkpath(m_root) || !safeDirectory(m_root, u".iput"_s, true))
        return fail(error, u"Cannot initialize staging directory or device identity"_s);
    if (QFileInfo::exists(devicePath(m_root))) {
        if (readDevice(error) != device)
            return fail(error, u"Staging folder belongs to a different or unreadable device"_s);
    } else {
        const QJsonObject json{
            {u"guid"_s, device.guid}, {u"model"_s, device.model}, {u"serial"_s, device.serial}};
        QTemporaryDir work(QDir(m_root).filePath(u".iput/device-XXXXXX"_s));
        if (!work.isValid())
            return fail(error, work.errorString());
        QSaveFile file(work.filePath(u"device.json"_s));
        const auto bytes = QJsonDocument(json).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return fail(error, file.errorString());
        if (!renameNewFile(file.fileName(), devicePath(m_root), error))
            return false;
    }
    const SqliteStore db(statePath(m_root));
    return (db.isOpen() && db.exec(stateSchema)) || fail(error, db.error());
}

std::optional<StagingDevice> StagingFolder::readDevice(QString *error) const {
    clearError(error);
    const auto path = devicePath(m_root);
    QFile file(path);
    if (!safeDirectory(m_root, u".iput"_s, false) || !QFileInfo(path).isFile() ||
        QFileInfo(path).isSymLink() || !file.open(QIODevice::ReadOnly)) {
        fail(error, u"Cannot read staging device identity"_s);
        return std::nullopt;
    }
    const auto json = QJsonDocument::fromJson(file.readAll()).object();
    StagingDevice device{json.value(u"guid"_s).toString(), json.value(u"model"_s).toString(),
                         json.value(u"serial"_s).toString()};
    if (!device.guid.isEmpty())
        return device;
    fail(error, u"Invalid staging device identity"_s);
    return std::nullopt;
}

std::optional<LastSyncRecord> StagingFolder::readLastSync(QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const SqliteStore db(statePath(m_root));
    if (!db.isOpen() || !db.exec(stateSchema)) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto stmt = db.prepare("SELECT path, dbid, fingerprint FROM last_sync");
    LastSyncRecord result;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        bool ok = false;
        const auto dbid = SqliteStore::text(stmt.get(), 1).toULongLong(&ok);
        if (!ok || dbid == 0 || !mediaKindForStagingPath(path)) {
            fail(error, u"Invalid last-sync record"_s);
            return std::nullopt;
        }
        result.insert(path, {dbid, SqliteStore::blob(stmt.get(), 2)});
    }
    if (rc == SQLITE_DONE)
        return result;
    fail(error, db.error());
    return std::nullopt;
}

bool StagingFolder::writeLastSync(const LastSyncRecord &record, QString *error) {
    if (!readDevice(error))
        return false;
    const SqliteStore db(statePath(m_root));
    if (!db.isOpen() || !db.exec(stateSchema) || !db.exec("BEGIN IMMEDIATE") ||
        !db.exec("DELETE FROM last_sync"))
        return fail(error, db.error());
    for (auto it = record.cbegin(); it != record.cend(); ++it) {
        if (!mediaKindForStagingPath(it.key()) || it->dbid == 0)
            return fail(error, u"Invalid last-sync path or track ID"_s);
        auto stmt = db.prepare("INSERT INTO last_sync VALUES (?, ?, ?)");
        if (!stmt || !SqliteStore::bind(stmt.get(), 1, it.key()) ||
            !SqliteStore::bind(stmt.get(), 2, QString::number(it->dbid)) ||
            !SqliteStore::bind(stmt.get(), 3, it->fingerprint) ||
            sqlite3_step(stmt.get()) != SQLITE_DONE)
            return fail(error, db.error());
    }
    if (!db.exec("COMMIT"))
        return fail(error, db.error());
    m_undo.clear();
    return true;
}

std::optional<StagingSnapshot> StagingFolder::scan(QString *error) const {
    const auto device = readDevice(error);
    if (!device)
        return std::nullopt;
    StagingSnapshot result;
    const QDir dir(m_root);
    for (const auto &name : {u"Music"_s, u"Music Videos"_s}) {
        const QFileInfo typed(dir.filePath(name));
        if (!typed.exists() && !typed.isSymLink())
            continue;
        const auto files = safeDirectory(m_root, name, false)
                               ? detail::listLocalFiles(typed.absoluteFilePath())
                               : std::nullopt;
        if (!files) {
            fail(error, u"Cannot list staging media folder"_s);
            return std::nullopt;
        }
        for (const auto &path : *files) {
            const QFileInfo info(path);
            const auto relative = dir.relativeFilePath(path);
            const auto kind = mediaKindForStagingPath(relative);
            if (!kind || sidecarOrPlaylist(info))
                continue;
            const auto hash = sha256File(path);
            if (hash.isEmpty()) {
                fail(error, u"Cannot fingerprint staging file: "_s + relative);
                return std::nullopt;
            }
            auto probed = m_media.readers.probe(path);
            probed.inputPath = path;
            result.insert(relative, {hash, quint64(info.size()), probed.durationMs, true,
                                     mediaProblem(probed, *kind)});
        }
    }
    if (readDevice(error) != device) {
        fail(error, u"Staging directory changed while scanning"_s);
        return std::nullopt;
    }
    return result;
}

std::optional<QList<LibraryPlaylist>> StagingFolder::scanPlaylists(QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const QFileInfo folder(QDir(m_root).filePath(u"Playlists"_s));
    if (safeDirectory(m_root, {}, false) && !folder.exists() && !folder.isSymLink())
        return QList<LibraryPlaylist>();
    const auto files = safeDirectory(m_root, u"Playlists"_s, false)
                           ? detail::listLocalFiles(folder.absoluteFilePath())
                           : std::nullopt;
    if (!files) {
        fail(error, u"Cannot list staging playlists"_s);
        return std::nullopt;
    }
    QList<LibraryPlaylist> result;
    for (const auto &path : *files) {
        const QFileInfo info(path);
        if (!isStagingPlaylistPath(QDir(m_root).relativeFilePath(path)))
            continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            fail(error, file.errorString());
            return std::nullopt;
        }
        const auto bytes = file.readAll();
        if (file.error() != QFileDevice::NoError) {
            fail(error, file.errorString());
            return std::nullopt;
        }
        const auto parsed = parseM3u8(bytes, info.absolutePath());
        if (isLocalPlaylist(parsed))
            result.append({path, parsed, true});
    }
    return result;
}

std::optional<QString> StagingFolder::stagePlaylist(const QString &name, const QStringList &members,
                                                    const QString &replace, QString *error) const {
    if (!readDevice(error) || !safeDirectory(m_root, u"Playlists"_s, true)) {
        fail(error, u"Cannot open a safe staging playlists directory"_s);
        return std::nullopt;
    }
    const QDir root(m_root);
    const QDir lists(root.filePath(u"Playlists"_s));
    QSet<QString> occupied;
    for (const auto &entry :
         lists.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
        occupied.insert(u"Playlists/"_s + entry);
    const auto relative = isStagingPlaylistPath(replace) && containsItem(replace)
                              ? replace
                              : stagingPlaylistPath(name, occupied);
    const auto destination = root.filePath(relative);
    const auto parent = QFileInfo(destination).absoluteDir();
    QList<PlaylistEntry> entries;
    for (const auto &member : members) {
        const auto path = existingMedia(m_root, member, error);
        if (path.isEmpty())
            return std::nullopt;
        entries.append({parent.relativeFilePath(path), path, std::nullopt});
    }
    const auto content = writeM3u8(entries);
    if (!content) {
        fail(error, u"Cannot write staging playlist entries"_s);
        return std::nullopt;
    }
    if (relative == replace) {
        QSaveFile file(destination);
        if (file.open(QIODevice::WriteOnly) && file.write(*content) == content->size() &&
            file.commit())
            return relative;
        fail(error, file.errorString());
        return std::nullopt;
    }
    QTemporaryDir work(lists.filePath(u".iput-playlist-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, work.errorString());
        return std::nullopt;
    }
    QFile file(work.filePath(u"playlist.m3u8"_s));
    if (!file.open(QIODevice::WriteOnly) || file.write(*content) != content->size() ||
        !file.flush()) {
        fail(error, file.errorString());
        return std::nullopt;
    }
    file.close();
    return renameNewFile(file.fileName(), destination, error) ? std::optional(relative)
                                                              : std::nullopt;
}

bool StagingFolder::containsItem(const QString &relativePath) const {
    return !existingItem(m_root, relativePath, nullptr).isEmpty();
}

std::optional<QString> StagingFolder::stageFromLibrary(const LibraryItem &item,
                                                       const StageOptions &options,
                                                       QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    if (!item.available ||
        (item.kind != LibraryKind::Music && item.kind != LibraryKind::MusicVideo) ||
        isCancelled(options)) {
        fail(error, u"Item is offline, unsupported or staging was cancelled"_s);
        return std::nullopt;
    }
    const auto source = absolute(item.path);
    auto probe = m_media.readers.probe(source);
    probe.inputPath = source;
    const auto hash = sha256File(source);
    if (hash.isEmpty() || hash != item.contentHash) {
        fail(error, u"Source changed since the library scan; rescan before staging"_s);
        return std::nullopt;
    }
    const auto kind = item.kind == LibraryKind::Music ? MediaKind::Music : MediaKind::MusicVideo;
    const auto action = decideStagingAction(probe, kind);
    if (action == StageAction::Reject) {
        fail(error, mediaProblem(probe, kind));
        return std::nullopt;
    }
    const auto tags = normalizedTags(item.tags, source, kind);
    const auto relative = targetFor(m_root, tags, false, error);
    if (!relative)
        return std::nullopt;
    const auto destination = QDir(m_root).filePath(*relative);
    QTemporaryDir work(QFileInfo(destination).absoluteDir().filePath(u".iput-stage-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, work.errorString());
        return std::nullopt;
    }
    const auto path = work.filePath(kind == MediaKind::Music ? u"media.mp3"_s : u"media.m4v"_s);
    if (action == StageAction::Copy) {
        if (reflinkOrCopy(source, path) == CopyResult::Failed || sha256File(path) != hash) {
            fail(error, u"Cannot copy the verified source"_s);
            return std::nullopt;
        }
    } else {
        if (options.converting)
            options.converting(*relative);
        if (!convertToWork(probe, hash, path, options, error))
            return std::nullopt;
    }
    const auto cover = chooseCover(probe, kind, work.path(), m_media.readers);
    if (kind == MediaKind::MusicVideo && cover.isEmpty()) {
        fail(error, u"Could not obtain an embedded cover, sidecar or video frame"_s);
        return std::nullopt;
    }
    if (!writeAndVerify(path, tags, cover, m_media, error))
        return std::nullopt;
    if (isCancelled(options) || sha256File(source) != hash) {
        fail(error, u"Staging cancelled or source changed"_s);
        return std::nullopt;
    }
    return renameNewFile(path, destination, error) ? relative : std::nullopt;
}

std::optional<QUuid> StagingFolder::unstage(const QString &relativePath, QString *error) {
    if (!readDevice(error))
        return std::nullopt;
    const auto path = existingItem(m_root, relativePath, error);
    if (path.isEmpty())
        return std::nullopt;
    QString trashPath;
    if (!QFile::moveToTrash(path, &trashPath)) {
        fail(error, u"Cannot move staging item to desktop Trash"_s);
        return std::nullopt;
    }
    const auto id = QUuid::createUuid();
    m_undo.insert(id, {relativePath, trashPath});
    return id;
}

bool StagingFolder::undoUnstage(const QUuid &token, QString *error) {
    if (!readDevice(error))
        return false;
    const auto it = m_undo.find(token);
    if (it == m_undo.end())
        return fail(error, u"Undo token is unknown or expired"_s);
    const QFileInfo source(it->trashPath);
    if (!source.isFile() || source.isSymLink() ||
        !safeDirectory(m_root, parentPart(it->relativePath), true))
        return fail(error, u"Trashed item or destination is no longer available"_s);
    if (!renameNewFile(it->trashPath, QDir(m_root).filePath(it->relativePath), error))
        return false;
    if (!cleanTrashInfo(it->trashPath) && error)
        *error = u"Restored file; could not remove the desktop Trash info entry"_s;
    m_undo.erase(it);
    return true;
}

std::optional<SavedLibraryTrack> StagingFolder::saveToLibrary(const QString &relativePath,
                                                              const QString &folder,
                                                              const LibraryIndex &index,
                                                              QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const auto source = existingMedia(m_root, relativePath, error);
    if (source.isEmpty())
        return std::nullopt;
    const auto root = absolute(folder);
    const auto folders = index.folders(error);
    if (!folders)
        return std::nullopt;
    bool available = false;
    for (const auto &entry : *folders)
        available |= entry.available && entry.path == root;
    if (!available || !safeDirectory(root, {}, false)) {
        fail(error, u"Choose a connected and indexed library folder"_s);
        return std::nullopt;
    }
    const auto kind = *mediaKindForStagingPath(relativePath);
    auto probe = m_media.readers.probe(source);
    probe.inputPath = source;
    const auto problem = mediaProblem(probe, kind);
    if (!problem.isEmpty()) {
        fail(error, problem);
        return std::nullopt;
    }
    const auto read = m_media.readers.tags(source, probe.container);
    if (!read) {
        fail(error, u"Cannot read staging tags"_s);
        return std::nullopt;
    }
    bool reused = false;
    const auto relative =
        targetFor(root, normalizedTags(read->tags, source, kind), true, error, source, &reused);
    if (!relative)
        return std::nullopt;
    const auto path = QDir(root).filePath(*relative);
    if (!reused && reflinkOrCopy(source, path) == CopyResult::Failed) {
        fail(error, u"Cannot copy staging item to library"_s);
        return std::nullopt;
    }
    const auto item = index.indexFile(root, path, error);
    return item ? std::optional(SavedLibraryTrack{path, item->id}) : std::nullopt;
}

std::optional<QString> StagingFolder::importDeviceTrack(const QString &sourcePath, TrackTags tags,
                                                        bool sourceIsBackup, QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const auto source = absolute(sourcePath);
    auto probe = m_media.readers.probe(source);
    probe.inputPath = source;
    if (probe.durationMs <= 0 || probe.sizeBytes <= 0 ||
        (tags.kind == MediaKind::Music && probe.container != Container::Mp3) ||
        (tags.kind == MediaKind::MusicVideo && probe.container != Container::Mp4)) {
        fail(error, u"Device media does not match the supported kind or is unreadable"_s);
        return std::nullopt;
    }
    const auto relative = targetFor(m_root, normalizedTags(tags, source, tags.kind), false, error);
    if (!relative)
        return std::nullopt;
    const auto destination = QDir(m_root).filePath(*relative);
    if (reflinkOrCopy(source, destination, !sourceIsBackup) == CopyResult::Failed) {
        fail(error, u"Cannot copy device media into staging"_s);
        return std::nullopt;
    }
    return relative;
}

} // namespace iput::core
