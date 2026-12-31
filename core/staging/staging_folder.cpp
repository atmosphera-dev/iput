// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/staging_folder.h"
#include "device/device_failure.h"
#include "device/gpod_database.h"
#include "files/media_generation.h"
#include "files/trash.h"
#include "io/one-pass-io.h"
#include "library/local_scan.h"
#include "library/sqlite_store.h"
#include "media/artwork.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/device_admission.h"
#include "media/music_video.h"
#include "media/primary_stream.h"
#include "media/probe.h"
#include "media/probe_cache.h"
#include "planner/planner.h"
#include "staging/media_kind.h"
#include "staging/scan_tags.h"
#include "staging/staging_path.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QDebug>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QStringConverter>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utility>

namespace iput::core {
namespace {

using detail::SqliteStore;
using namespace Qt::StringLiterals;

constexpr auto stateSchema = "CREATE TABLE IF NOT EXISTS last_sync (path TEXT PRIMARY KEY, "
                             "dbid TEXT NOT NULL, fingerprint BLOB NOT NULL)";
constexpr auto mountSchema =
    "CREATE TABLE IF NOT EXISTS last_sync_mounts (folder TEXT PRIMARY KEY, "
    "mounted INTEGER NOT NULL)";
constexpr auto undoSchema = "CREATE TABLE IF NOT EXISTS staging_undo ("
                            "token TEXT NOT NULL, path TEXT NOT NULL, trash TEXT NOT NULL, "
                            "hash BLOB NOT NULL, PRIMARY KEY (token, path))";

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
    const auto split = relative.lastIndexOf(u'/');
    return split < 0 ? QString{} : relative.left(split);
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

// This cache is rebuildable; the authoritative last-sync record is separate.
// Bump the table version when inspection rules or payloads change.
class MediaScanCache {
public:
    MediaScanCache(const QString &root, QString scope) : m_db(statePath(root)), m_scope(scope) {
        if (m_db.exec("CREATE TABLE IF NOT EXISTS media_scan_v1 ("
                      "scope TEXT NOT NULL, path TEXT NOT NULL, generation TEXT NOT NULL, "
                      "fingerprint BLOB NOT NULL, inspection BLOB, PRIMARY KEY(scope,path))")) {
            m_read = m_db.prepare("SELECT fingerprint, inspection FROM media_scan_v1 "
                                  "WHERE scope=? AND path=? AND generation=?");
        }
    }

    struct Record {
        QByteArray fingerprint, inspection;
    };

    Record lookup(const QString &path, const FileGeneration &identity) const {
        return lookup(path, identity.key());
    }

    // Device files are keyed by their reconnect-stable identity, never inode or device.
    Record lookup(const MountedFileGeneration &identity) const {
        return lookup(identity.path, identity.key());
    }

    Record lookup(const QString &path, const QString &generation) const {
        auto *stmt = m_read.get();
        if (!stmt)
            return {};
        const auto reset = qScopeGuard([stmt] { sqlite3_reset(stmt); });
        if (!bindFile(stmt, path, generation) || sqlite3_step(stmt) != SQLITE_ROW)
            return {};
        auto hash = SqliteStore::blob(stmt, 0);
        if (!hash.isEmpty() && hash.size() != 32)
            return {};
        return {std::move(hash), SqliteStore::blob(stmt, 1)};
    }

    void remember(const QString &path, const FileGeneration &identity, Record record) {
        remember(path, identity.key(), std::move(record));
    }

    void remember(const MountedFileGeneration &identity, Record record) {
        remember(identity.path, identity.key(), std::move(record));
    }

    void remember(const QString &path, const QString &generation, Record record) {
        if (m_read && (record.fingerprint.size() == 32 || !record.inspection.isEmpty()))
            m_pending.append({path, generation, std::move(record)});
    }

    void save() {
        const auto clear = qScopeGuard([&] { m_pending.clear(); });
        if (m_pending.isEmpty() || !m_db.exec("BEGIN IMMEDIATE"))
            return;
        auto rollback = qScopeGuard([&] { m_db.exec("ROLLBACK"); });
        auto stmt = m_db.prepare("INSERT OR REPLACE INTO media_scan_v1 VALUES(?,?,?,?,?)");
        for (const auto &[path, generation, item] : m_pending) {
            if (!stmt || !bindFile(stmt.get(), path, generation) ||
                !SqliteStore::bind(stmt.get(), 4, item.fingerprint) ||
                !SqliteStore::bind(stmt.get(), 5, item.inspection) ||
                sqlite3_step(stmt.get()) != SQLITE_DONE)
                return;
            sqlite3_reset(stmt.get());
        }
        if (m_db.exec("COMMIT"))
            rollback.dismiss();
    }

private:
    bool bindFile(sqlite3_stmt *stmt, const QString &path, const QString &generation) const {
        return SqliteStore::bind(stmt, 1, m_scope) && SqliteStore::bind(stmt, 2, path) &&
               SqliteStore::bind(stmt, 3, generation);
    }

    const SqliteStore m_db;
    const QString m_scope;
    SqliteStore::Statement m_read{nullptr, sqlite3_finalize};
    struct Entry {
        QString path, generation;
        Record record;
    };
    QList<Entry> m_pending;
};

QString scanToolKey(const StagingMedia &media) {
    if (media.readers.probe)
        return u"injected reader"_s;
    const auto tool = QStandardPaths::findExecutable(u"ffprobe"_s);
    const auto file = FileGeneration::read(tool);
    return file ? tool + u':' + file->key() : QString{};
}

QString devicePath(const QString &root) {
    return QDir(root).filePath(u".iput/device.json"_s);
}

// `name` is the file's real path when the probe refers to it by descriptor.
QString mediaProblem(const ProbeResult &probe, MediaKind kind, const QString &name = {}) {
    if (kind == MediaKind::Music) {
        const auto music = musicAudioFormat(probe);
        if (!music.format && !convertibleMusic(probe) &&
            convertibleMusicSuffix(QFileInfo(name.isEmpty() ? probe.inputPath : name).suffix()))
            return userReason(MediaFailure::Unreadable, MediaOperation::Inspect);
        return music.compatibility.reason;
    }
    if (probe.container != Container::Mp4)
        return u"Music Videos require Classic-compatible MP4"_s;
    const auto compatibility = ipodCompatibility(probe);
    if (compatibility.status != CompatibilityStatus::Ready)
        return compatibility.reason;
    if (kind == MediaKind::MusicVideo && !isClassicVideoDerivative(probe))
        return u"Video needs baked rotation, square pixels and a legacy fast-start MP4 layout"_s;
    return {};
}

// Everything a scan needs to know about a staged file besides its hash.
struct StagingInspection {
    ProbeResult probe;
    TrackTags tags;
    bool hasCover = false;
    QString compatibility, admission, sidecars, thumbnail;
    QByteArray payload; // For the scan cache; empty when the inspection must be repeated.
};

// `readPath` names the same file as `path`, usually through an open descriptor.
StagingInspection inspectStagingMedia(const StagingMedia &media, const QString &path,
                                      const QString &readPath, MediaKind kind, qint64 size,
                                      ProbeResult probe,
                                      const std::optional<MediaError> &probeError,
                                      const QString &toolKey, const MediaProcess &process) {
    StagingInspection result;
    probe.inputPath = readPath;
    probe.sizeBytes = size;
    result.compatibility = probeError ? userReason(probeError->kind, MediaOperation::Scan)
                                      : mediaProblem(probe, kind, path);
    probe.inputPath = path;
    const auto metadata = media.readers.tags(path, probe.container);
    result.tags = metadata ? metadata->tags : TrackTags{};
    result.hasCover = metadata && coverFormat(metadata->cover) != CoverFormat::Unknown &&
                      !isDummyCoverHash(metadata->cover);
    result.sidecars = !result.hasCover && !media.artworkCache.isEmpty()
                          ? artworkSidecarGeneration(path)
                          : QString{};
    result.thumbnail =
        media.artworkCache.isEmpty()
            ? QString{}
            : cacheArtworkThumbnail(
                  media.artworkCache,
                  readArtworkCover(path, kind, result.hasCover ? metadata->cover : QByteArray{},
                                   process, media.artworkCache, &probe),
                  process, path);
    if (result.compatibility.isEmpty() || probeError) {
        if (!probeError) {
            result.admission =
                deviceAdmission(path, probe, kind, metadata ? metadata->cover : QByteArray{});
            if (result.admission.isEmpty() && !metadata)
                result.admission = u"Cannot read staged track metadata: "_s + path;
        } else if (metadata) {
            // ffprobe can fail on an attached picture before returning audio metadata.
            result.admission = deviceArtworkAdmission(path, metadata->cover);
        }
    }
    // A transient probe/tag read failure must not become a permanent rejection.
    if (!probeError && (metadata || !result.compatibility.isEmpty()) && !toolKey.isEmpty() &&
        detail::reusableProbe(probe))
        result.payload = QJsonDocument(QJsonObject{{u"tool"_s, toolKey},
                                                   {u"probe"_s, detail::encodeProbeResult(probe)},
                                                   {u"compatibility"_s, result.compatibility},
                                                   {u"admission"_s, result.admission},
                                                   {u"tags"_s, detail::encodeScanTags(result.tags)},
                                                   {u"hasCover"_s, result.hasCover},
                                                   {u"sidecars"_s, result.sidecars},
                                                   {u"thumbnail"_s, result.thumbnail},
                                                   {u"artworkCache"_s, media.artworkCache}})
                             .toJson(QJsonDocument::Compact);
    result.probe = std::move(probe);
    return result;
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

class PendingTarget {
public:
    explicit PendingTarget(QString path, StagingNameAllocator *owner = nullptr)
        : relative(std::move(path)), names(owner) {
        if (names)
            names->reservePending(relative);
    }
    ~PendingTarget() { finish(false); }
    PendingTarget(PendingTarget &&other) noexcept
        : relative(std::move(other.relative)), names(std::exchange(other.names, nullptr)) {}
    PendingTarget &operator=(PendingTarget &&other) noexcept {
        finish(false);
        relative = std::move(other.relative);
        names = std::exchange(other.names, nullptr);
        return *this;
    }
    void finish(bool published) {
        if (auto *owner = std::exchange(names, nullptr))
            owner->finishPending(relative, published);
    }
    QString relative;

private:
    StagingNameAllocator *names;
};

std::optional<PendingTarget> targetFor(StagingNameAllocator &names, const QString &root,
                                       const TrackTags &tags, bool library, QString *error,
                                       const ProbeResult &probe, const QString &reuseSource = {},
                                       bool *reused = nullptr, const QString &current = {},
                                       const LastSyncRecord &previous = {},
                                       std::optional<MusicAudioFormat> convertedFormat = {}) {
    TrackTags naming = tags;
    if (library)
        naming.albumArtists = naming.artists;
    const auto audioFormat =
        convertedFormat.value_or(musicAudioFormat(probe).format.value_or(MusicAudioFormat::Mp3));
    const auto typed = stagingPathFor(naming, tags.kind, {}, audioFormat);
    if (typed.isEmpty()) {
        fail(error, u"Unsupported staging media kind"_s);
        return std::nullopt;
    }
    const auto prefix = typed.left(typed.indexOf(u'/') + 1);
    const auto intendedPath = library ? typed.mid(prefix.size()) : typed;
    names.load(); // Whole-root collision information is useful, but not required for this parent.
    if (!safeDirectory(root, parentPart(intendedPath), true)) {
        fail(error, u"Cannot create a safe destination directory"_s);
        return std::nullopt;
    }
    if (!names.loadParent(intendedPath)) {
        fail(error, u"Cannot list destination folder"_s);
        return std::nullopt;
    }
    if (reused)
        *reused = false;
    QSet<QString> tracked;
    const QDir dir(root);
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
        if (it.key() != current)
            tracked.insert(stagingCollisionKey(it.key()));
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
        for (const auto &relative : names.filesIn(parentPart(typed.mid(prefix.size())))) {
            const auto file = dir.filePath(relative);
            const QFileInfo candidate(file);
            if (candidate.path() == intended.path() && candidate.suffix() == intended.suffix() &&
                !candidate.fileName().startsWith(u'.') &&
                safeDirectory(root, parentPart(relative), false) && candidate.isFile() &&
                !candidate.isSymLink() && candidate.size() == size &&
                sha256File(file) == fingerprint) {
                if (reused)
                    *reused = true;
                return PendingTarget(relative);
            }
        }
    }
    const auto candidate =
        allocateStagingPath(naming, tags.kind, audioFormat, [&](const QString &path) {
            const auto relative = library ? path.mid(prefix.size()) : path;
            return names.occupied(relative, current) || tracked.contains(stagingCollisionKey(path));
        });
    const auto relative = library ? candidate.mid(prefix.size()) : candidate;
    return PendingTarget(relative, &names);
}

std::optional<QStringList> listDestinationEntries(const QString &path, bool recursive,
                                                  QSet<QString> &unlistable) {
    const QFileInfo directory(path);
    if (!directory.isDir() || !directory.isReadable() || directory.isSymLink())
        return std::nullopt;
    namespace fs = std::filesystem;
    QStringList files;
    const QDir root(path);
    QStringList pending{path};
    while (!pending.isEmpty()) {
        const auto next = pending.takeLast();
        std::error_code error;
        for (fs::directory_iterator it(QFile::encodeName(next).constData(), error), end;
             !error && it != end; it.increment(error)) {
            const auto child = QFile::decodeName(it->path().c_str());
            files.append(root.relativeFilePath(child));
            if (recursive) {
                std::error_code statusError;
                if (fs::is_directory(it->symlink_status(statusError)))
                    pending.append(child);
                else if (statusError)
                    unlistable.insert(root.relativeFilePath(child));
            }
        }
        if (error) {
            if (next == path)
                return std::nullopt;
            unlistable.insert(root.relativeFilePath(next));
        }
    }
    return files;
}

bool refreshPublishConflict(StagingNameAllocator &names, const QString &relative, int error) {
    return error == EEXIST && names.refresh(relative);
}

bool publicationAllowed(bool cancelled, QString *error) {
    return !cancelled || fail(error, u"Media publication cancelled"_s);
}

QByteArray normalizedCover(const QByteArray &bytes, MediaKind kind, const QString &workDir,
                           const CoverNormalizer &normalizer, const MediaProcess &process,
                           const QString &source, std::optional<MediaError> &error) {
    if (bytes.isEmpty() || isDummyCoverHash(bytes) || !normalizer)
        return {};
    const auto maxDim = kind == MediaKind::Music ? 600 : 400;
    if (const auto fn = normalizer.target<decltype(&normalizeCoverArt)>();
        fn && *fn == normalizeCoverArt)
        return normalizeCoverArtWithProcess(bytes, maxDim, workDir, process, source, error);
    return normalizer(bytes, maxDim, workDir);
}

QByteArray chooseCover(const ProbeResult &probe, MediaKind kind, const QString &workDir,
                       const QByteArray &embedded, const CoverNormalizer &normalizer,
                       const MediaProcess &process, std::optional<MediaError> &error,
                       bool *normalizationFailed = nullptr, const QString &artworkCache = {}) {
    const auto normal = [&](const QByteArray &bytes) {
        const auto cover =
            normalizedCover(bytes, kind, workDir, normalizer, process, probe.inputPath, error);
        if (normalizationFailed && cover.isEmpty() && !bytes.isEmpty() && !isDummyCoverHash(bytes))
            *normalizationFailed = true;
        return cover;
    };
    return normal(readArtworkCover(probe.inputPath, kind, embedded, process, artworkCache, &probe,
                                   false, &error));
}

bool isCancelled(const StageOptions &options) {
    return options.conversion.cancel && options.conversion.cancel->load();
}

struct ConversionChoice {
    Framing framing = Framing::Pad;
    std::optional<PictureArea> picture;
};

// The picture comes from the per-content cache, so an unchanged source is not sampled again.
std::optional<ConversionChoice> chooseConversion(const ProbeResult &probe, const QByteArray &hash,
                                                 FramingPreference preference,
                                                 const MediaProcess &process) {
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    if (!video)
        return std::nullopt;
    // Bars baked into the source; iPut's own pad is added later and never measured.
    const auto picture = pictureAreaWithDefaultCache(hash, probe, process);
    if (process.cancelled())
        return std::nullopt;
    return ConversionChoice{chooseFraming(*video, preference, picture), picture};
}

bool convertAudioToWork(const ProbeResult &probe, const QByteArray &hash, const QString &workPath,
                        const QString &cache, const StageOptions &options,
                        const MediaProcess &process, QString *error, QString *recipe) {
    const auto id = audioConversionRecipeId(options.audioFormat);
    if (recipe)
        *recipe = id;
    const auto version = mediaToolVersion(u"ffmpeg"_s, process.cancel);
    const auto effective = effectiveAudioEncodeRecipe(probe, options.audioFormat, version);
    const auto build = [&](const QString &output, QString *problem) {
        const auto result =
            runAudioConversion(probe, options.audioFormat, output, options.conversion);
        if (!result.ok) {
            process.logFailure(probe.inputPath, *result.error);
            return fail(problem, userReason(result.error->kind, MediaOperation::Convert));
        }
        return (sha256File(probe.inputPath) == hash && !isCancelled(options)) ||
               fail(problem, u"Conversion cancelled or source changed"_s);
    };
    return effective.isEmpty() ? build(workPath, error)
                               : copyCachedDerivative(cache, hash, id + u'\n' + effective, workPath,
                                                      build, options.conversion.cancel, error);
}

bool convertToWork(const ProbeResult &probe, const QByteArray &hash, const QString &workPath,
                   const StageOptions &options, QString *error, QString *recipe = nullptr) {
    const auto cacheBase = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (options.cacheDirectory.isEmpty() && cacheBase.isEmpty())
        return fail(error, u"No writable cache directory configured"_s);
    const auto cache = options.cacheDirectory.isEmpty()
                           ? QDir(cacheBase).absoluteFilePath(u"iput/converted"_s)
                           : absolute(options.cacheDirectory);
    if (!QDir().mkpath(cache))
        return fail(error, u"Cannot create conversion cache"_s);
    QString diagnosis;
    const MediaProcess process{options.conversion.cancel, options.conversion.runner,
                               options.reportDiagnostic};
    if (convertibleMusic(probe))
        return convertAudioToWork(probe, hash, workPath, cache, options, process, error, recipe);
    if (!selectPrimaryStream(probe, StreamType::Video))
        return fail(error, u"No primary video stream"_s);
    const auto choice = chooseConversion(probe, hash, options.framing, process);
    if (!choice)
        return fail(error, u"Conversion cancelled"_s);
    auto conversion = options.conversion;
    conversion.picture = choice->picture;
    const auto framing = choice->framing;
    if (recipe)
        *recipe = derivedRecipe(framing, choice->picture);
    const auto candidates = encoderCandidates(probeVaapi(options.conversion.renderNode, process));
    const auto version = mediaToolVersion(u"ffmpeg"_s, process.cancel);
    for (const auto encoder : candidates) {
        if (isCancelled(options))
            return fail(error, u"Conversion cancelled"_s);
        const auto effective = effectiveEncodeRecipe(probe, framing, encoder, conversion.renderNode,
                                                     version, conversion.picture);
        const auto build = [&](const QString &output, QString *problem) {
            const auto result =
                runConversionWithEncoder(probe, framing, output, encoder, conversion);
            if (!result.ok) {
                process.logFailure(probe.inputPath, *result.error);
                return fail(problem, userReason(result.error->kind, MediaOperation::Convert));
            }
            return (sha256File(probe.inputPath) == hash && !isCancelled(options)) ||
                   fail(problem, u"Conversion cancelled or source changed"_s);
        };
        if (effective.isEmpty()) {
            if (build(workPath, &diagnosis))
                return true;
        } else if (copyCachedDerivative(cache, hash,
                                        conversionRecipeId(framing, encoder) + u'\n' + effective,
                                        workPath, build, options.conversion.cancel, &diagnosis)) {
            return true;
        }
    }
    return fail(error, diagnosis.isEmpty() ? u"Cannot prepare converted video"_s : diagnosis);
}

bool writeAndVerify(const QString &path, const TrackTags &tags, const ArtworkIntent &artwork,
                    const StagingMedia &media, QString *error, const MediaProcess &process,
                    bool requireReady = true) {
    const auto writeError =
        media.write ? (media.write(path, tags, artwork)
                           ? std::nullopt
                           : std::optional(MediaError{MediaFailure::TagWriteFailed, {}}))
                    : writeMediaTags(path, tags, artwork);
    if (writeError) {
        process.logFailure(path, *writeError);
        return fail(error, userReason(writeError->kind, MediaOperation::Tags));
    }
    std::optional<MediaError> probeError;
    auto verified = readMediaProbe(media.readers, path, &probeError, process);
    if (probeError)
        return fail(error, userReason(probeError->kind, MediaOperation::Tags));
    verified.inputPath = path;
    const auto problem = mediaProblem(verified, tags.kind);
    if (requireReady && !problem.isEmpty())
        return fail(error, problem);
    const auto read = media.readers.tags(path, verified.container);
    const auto format = musicAudioFormatForSuffix(QFileInfo(path).suffix());
    return (read && tagsMatch(read->tags, tags) &&
            (artwork.mode == ArtworkIntent::Preserve || read->cover == artwork.bytes) &&
            (format != MusicAudioFormat::AacM4a || read->mp4MediaType == 1) &&
            (tags.kind != MediaKind::MusicVideo || read->mp4MediaType == 6)) ||
           fail(error, userReason(MediaFailure::VerifyFailed, MediaOperation::Tags));
}

struct PlaylistChange {
    QString path;
    QByteArray before;
    QByteArray after;
};

std::optional<QList<PlaylistChange>> playlistChanges(const QString &root, const QString &oldPath,
                                                     const QString &newPath, QString *error) {
    const QFileInfo folder(QDir(root).filePath(u"Playlists"_s));
    QList<PlaylistChange> changes;
    if (!folder.exists() && !folder.isSymLink())
        return changes;
    const auto files = safeDirectory(root, u"Playlists"_s, false)
                           ? detail::listLocalFiles(folder.absoluteFilePath())
                           : std::nullopt;
    if (!files) {
        fail(error, u"Cannot list staging playlists"_s);
        return std::nullopt;
    }
    for (const auto &path : *files) {
        if (!isStagingPlaylistPath(QDir(root).relativeFilePath(path)))
            continue;
        auto input = readPlaylistBytes(path);
        if (!input) {
            fail(error, input.message);
            return std::nullopt;
        }
        const auto after =
            replaceM3u8Path(input.bytes, QFileInfo(path).absolutePath(), oldPath, newPath);
        if (after != input.bytes)
            changes.append({path, std::move(input.bytes), after});
    }
    return changes;
}

bool saveBytes(const QString &path, const QByteArray &bytes, QString *error) {
    QSaveFile file(path);
    return (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
            file.commit()) ||
           fail(error, deviceFailure(DeviceFailure::FileUnavailable, file.errorString(), path));
}

bool applyPlaylistChange(const QString &root, const PlaylistChange &change, QString *error) {
    const auto relative = QDir(root).relativeFilePath(change.path);
    if (existingItem(root, relative, error).isEmpty())
        return false;
    const auto original = readPlaylistBytes(change.path);
    if (!original)
        return fail(error, original.message);
    if (original.bytes != change.before)
        return fail(error, u"Staging playlist changed during the edit"_s);
    return saveBytes(change.path, change.after, error);
}

bool publishRewrite(const QString &root, const QString &oldRelative, const QString &newRelative,
                    const QString &edited, const QByteArray &fingerprint, QTemporaryDir &work,
                    QString *error, int *publishError) {
    const QDir dir(root);
    const auto source = existingMedia(root, oldRelative, error);
    if (source.isEmpty() || sha256File(source) != fingerprint)
        return fail(error, u"Staging file changed during the edit"_s);
    if (oldRelative == newRelative)
        return exchangeFiles(edited, source, error);

    const auto destination = dir.filePath(newRelative);
    const auto changes = playlistChanges(root, source, destination, error);
    if (!changes)
        return false;
    const SqliteStore db(statePath(root));
    if (!db.isOpen() || !db.exec(stateSchema) || !db.exec("BEGIN IMMEDIATE"))
        return fail(error, db.error());
    // The SQL update preserves both the original device ID and the last-synced hash.
    auto update = db.prepare("UPDATE last_sync SET path = ? WHERE path = ? AND NOT EXISTS "
                             "(SELECT 1 FROM last_sync WHERE path = ?)");
    if (!update || !SqliteStore::bind(update.get(), 1, newRelative) ||
        !SqliteStore::bind(update.get(), 2, oldRelative) ||
        !SqliteStore::bind(update.get(), 3, newRelative) ||
        sqlite3_step(update.get()) != SQLITE_DONE)
        return fail(error, db.error());
    auto oldKey = db.prepare("SELECT 1 FROM last_sync WHERE path = ?");
    if (!oldKey || !SqliteStore::bind(oldKey.get(), 1, oldRelative) ||
        sqlite3_step(oldKey.get()) != SQLITE_DONE)
        return fail(error, u"Destination already has a last-sync record"_s);

    if (!safeDirectory(root, parentPart(newRelative), false) ||
        !renameNewFile(edited, destination, error, publishError))
        return false;
    qsizetype updated = 0;
    bool movedSource = false;
    const auto backup = work.filePath(u"original"_s);
    auto rollback = qScopeGuard([&] {
        bool restored = !movedSource || renameNewFile(backup, source);
        // Keep both files if the original cannot be moved back safely.
        if (restored)
            restored = QFile::remove(destination);
        for (qsizetype i = 0; i < updated; ++i) {
            const auto &saved = changes->at(i);
            if (!applyPlaylistChange(root, {saved.path, saved.after, saved.before}, nullptr))
                restored = false;
        }
        if (!restored) {
            work.setAutoRemove(false);
            fail(error, u"Could not fully roll back the staging edit. Check "_s + work.path());
        }
    });
    for (const auto &change : *changes) {
        if (!applyPlaylistChange(root, change, error))
            return false;
        ++updated;
    }
    if (!renameNewFile(source, backup, error))
        return false;
    movedSource = true;
    if (!db.exec("COMMIT"))
        return fail(error, db.error());
    rollback.dismiss();
    return true;
}

} // namespace

StagingNameAllocator::StagingNameAllocator(QString root, Lister lister)
    : m_root(std::move(root)), m_lister(std::move(lister)) {}

bool StagingNameAllocator::merge(const QString &parent, bool recursive) {
    const auto path = QDir(m_root).filePath(parent.isEmpty() ? u"."_s : parent);
    const auto listed = m_lister ? m_lister(path, recursive)
                                 : listDestinationEntries(path, recursive, m_unlistable);
    if (!listed)
        return false;
    for (const auto &name : *listed)
        remember(parent.isEmpty() ? name : parent + u'/' + name);
    if (!recursive) {
        m_listedParents.insert(parent);
        m_unlistable.remove(parent);
    }
    return true;
}

bool StagingNameAllocator::load() {
    if (!m_loaded)
        m_loaded = merge({}, true);
    return m_loaded;
}

bool StagingNameAllocator::loadParent(const QString &relative) {
    const auto parent = parentPart(relative);
    return m_listedParents.contains(parent) || merge(parent, false);
}

bool StagingNameAllocator::refresh(const QString &relative) {
    const auto parent = parentPart(relative);
    m_listedParents.remove(parent);
    return safeDirectory(m_root, parent, false) && merge(parent, false);
}

bool StagingNameAllocator::occupied(const QString &relative, const QString &except) const {
    const auto key = stagingCollisionKey(relative);
    if (m_pending.contains(key))
        return true;
    const auto entries = m_paths.constFind(key);
    return entries != m_paths.cend() && (entries->size() != 1 || !entries->contains(except));
}

QStringList StagingNameAllocator::filesIn(const QString &parent) const {
    auto paths = m_children.value(parent).values();
    std::sort(paths.begin(), paths.end());
    return paths;
}

void StagingNameAllocator::remember(const QString &relative) {
    m_paths[stagingCollisionKey(relative)].insert(relative);
    m_children[parentPart(relative)].insert(relative);
}

void StagingNameAllocator::reservePending(const QString &relative) {
    m_pending.insert(stagingCollisionKey(relative));
}

void StagingNameAllocator::finishPending(const QString &relative, bool published) {
    m_pending.remove(stagingCollisionKey(relative));
    if (published)
        remember(relative);
}

void StagingNameAllocator::release(const QString &relative) {
    const auto folded = stagingCollisionKey(relative);
    auto it = m_paths.find(folded);
    if (it != m_paths.end() && it->remove(relative) && it->isEmpty())
        m_paths.erase(it);
    m_children[parentPart(relative)].remove(relative);
}

void applyStagedItemEdits(TrackTags &tags, const StagedItemEdits &edits) {
    if (edits.title)
        tags.title = stripTransportChars(*edits.title);
    if (edits.artist)
        tags.artists = singleCredit(stripTransportChars(*edits.artist));
    if (edits.album)
        tags.album = stripTransportChars(*edits.album);
    if (edits.albumArtist)
        tags.albumArtists = singleCredit(stripTransportChars(*edits.albumArtist));
    if (edits.trackNumber)
        tags.trackNumber = *edits.trackNumber;
    if (edits.discNumber)
        tags.discNumber = *edits.discNumber;
    if (tags.kind == MediaKind::MusicVideo)
        tags = applyMusicVideoRules(tags);
}

StageAction decideStagingAction(const ProbeResult &probe, MediaKind kind) {
    if (probe.durationMs <= 0 || probe.sizeBytes <= 0)
        return StageAction::Reject;
    if (mediaProblem(probe, kind).isEmpty())
        return StageAction::Copy;
    if (kind == MediaKind::Music && convertibleMusic(probe))
        return StageAction::Convert;
    if (kind == MediaKind::MusicVideo && selectPrimaryStream(probe, StreamType::Audio) &&
        selectPrimaryStream(probe, StreamType::Video) && probe.ordinaryUnencryptedMp4 != false)
        return StageAction::Convert;
    return StageAction::Reject;
}

QString derivedRecipe(Framing framing, const std::optional<PictureArea> &picture) {
    auto recipe = u"classic-h264-v1/"_s + (framing == Framing::Crop ? u"crop"_s : u"pad"_s);
    if (picture)
        recipe += u'/' + pictureCropFilter(*picture);
    return recipe;
}

QString conversionRecipeId(Framing framing, VideoEncoder encoder) {
    return u"classic-h264-v1/"_s + (framing == Framing::Crop ? u"crop/"_s : u"pad/"_s) +
           (encoder == VideoEncoder::Vaapi ? u"h264_vaapi"_s : u"libx264"_s);
}

QString audioConversionRecipeId(MusicAudioFormat format) {
    return u"classic-audio-v1/"_s +
           (format == MusicAudioFormat::AacM4a ? u"aac-256"_s : u"mp3-256"_s);
}

StagingFolder::StagingFolder(const QString &root, StagingMedia media)
    : m_root(absolute(root)), m_media(std::move(media)) {
    if (!m_media.readers.tags)
        m_media.readers.tags = readTags;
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
            return fail(error,
                        deviceFailure(DeviceFailure::FileUnavailable, work.errorString(), m_root));
        QSaveFile file(work.filePath(u"device.json"_s));
        const auto bytes = QJsonDocument(json).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return fail(error, deviceFailure(DeviceFailure::FileUnavailable, file.errorString(),
                                             file.fileName()));
        if (!renameNewFile(file.fileName(), devicePath(m_root), error))
            return false;
    }
    const SqliteStore db(statePath(m_root));
    return (db.isOpen() && db.exec(stateSchema)) || fail(error, db.error());
}

std::optional<StagingDevice> StagingFolder::readDevice(QString *error) const {
    clearError(error);
    const auto path = devicePath(m_root);
    if (!safeDirectory(m_root, u".iput"_s, false) || !QFileInfo(path).isFile() ||
        QFileInfo(path).isSymLink()) {
        fail(error, u"Cannot read staging device identity"_s);
        return std::nullopt;
    }
    const auto input = readBounded(path, InputBudget::stagingIdentity);
    if (!input) {
        fail(error, input.message);
        return std::nullopt;
    }
    const auto json = QJsonDocument::fromJson(input.bytes).object();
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

bool StagingFolder::writeLastSync(const LastSyncRecord &record, QString *error,
                                  const TypedFolderMounts &observedMounts) {
    return storeLastSync(record, observedMounts, false, error);
}

bool StagingFolder::replaceLastSync(const LastSyncRecord &record, const TypedFolderMounts &mounts,
                                    QString *error) {
    return storeLastSync(record, mounts, true, error);
}

bool StagingFolder::storeLastSync(const LastSyncRecord &record, const TypedFolderMounts &mounts,
                                  bool replaceMounts, QString *error) {
    if (!readDevice(error))
        return false;
    const SqliteStore db(statePath(m_root));
    if (!db.isOpen() || !db.exec(stateSchema) || !db.exec(mountSchema) || !db.exec(undoSchema) ||
        !db.exec("BEGIN IMMEDIATE") || !db.exec("DELETE FROM last_sync") ||
        (replaceMounts && !db.exec("DELETE FROM last_sync_mounts")))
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
    for (auto it = mounts.cbegin(); it != mounts.cend(); ++it) {
        auto stmt = db.prepare("INSERT OR REPLACE INTO last_sync_mounts VALUES (?, ?)");
        if (!stmt || !SqliteStore::bind(stmt.get(), 1, it.key()) ||
            sqlite3_bind_int(stmt.get(), 2, it.value()) != SQLITE_OK ||
            sqlite3_step(stmt.get()) != SQLITE_DONE)
            return fail(error, db.error());
    }
    if (!db.exec("DELETE FROM staging_undo") || !db.exec("COMMIT"))
        return fail(error, db.error());
    return true;
}

namespace {

struct StagingScanEntry {
    QFileInfo file;
    QString relative;
    MediaKind kind;
};

} // namespace

std::optional<TypedFolderMounts> StagingFolder::readLastSyncMounts(QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const SqliteStore db(statePath(m_root));
    if (!db.isOpen() || !db.exec(mountSchema)) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto stmt = db.prepare("SELECT folder, mounted FROM last_sync_mounts");
    TypedFolderMounts mounts;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        mounts.insert(SqliteStore::text(stmt.get(), 0), sqlite3_column_int(stmt.get(), 1) != 0);
    if (rc == SQLITE_DONE)
        return mounts;
    fail(error, db.error());
    return std::nullopt;
}

namespace {

std::optional<quint64> filesystemDevice(const QString &path, std::error_code &error) {
    struct stat info{};
    if (::stat(QFile::encodeName(path).constData(), &info) == 0)
        return info.st_dev;
    error.assign(errno, std::generic_category());
    return std::nullopt;
}

bool hasRecordsIn(const LastSyncRecord &record, const QString &folder) {
    auto it = record.lowerBound(folder + u'/');
    return it != record.cend() && detail::pathAtOrBelow(it.key(), folder);
}

QStringList scanTypedFolder(const QDir &root, const QString &name, quint64 rootDevice,
                            const LastSyncRecord &record, const TypedFolderMounts &previousMounts,
                            StagingCoverage &coverage,
                            const decltype(StagingMedia::filesystemDevice) &readDevice) {
    namespace fs = std::filesystem;
    std::error_code error;
    const auto path = root.filePath(name);
    const auto status = fs::symlink_status(QFile::encodeName(path).constData(), error);
    if (fs::is_symlink(status)) {
        coverage.uncertain.append(detail::symlinkRegion(name));
        return {};
    }
    if (status.type() == fs::file_type::not_found) {
        if (hasRecordsIn(record, name))
            coverage.uncertain.append({name, u"The %1 folder is missing"_s.arg(name)});
        else
            coverage.observedMounts.insert(name, false);
        return {};
    }
    const auto device = readDevice(path, error);
    if (!device) {
        coverage.uncertain.append({name, detail::localScanError(error)});
        return {};
    }
    const auto files = detail::listCoveredLocalFiles(root, name, coverage.uncertain);
    const auto listedDevice = readDevice(path, error);
    if (previousMounts.value(name) && (*device == rootDevice || listedDevice == rootDevice))
        coverage.uncertain.append(
            {name, u"The %1 folder was on another drive that is not mounted"_s.arg(name)});
    else if (!listedDevice)
        coverage.uncertain.append({name, detail::localScanError(error)});
    else if (*listedDevice != *device)
        coverage.uncertain.append(
            {name, u"The %1 folder changed drives while being listed"_s.arg(name)});
    if (!isUncertainStagingPath(name, coverage.uncertain))
        coverage.observedMounts.insert(name, *device != rootDevice);
    return files;
}

QList<StagingScanEntry>
stagingScanEntries(const QDir &dir, quint64 rootDevice, const LastSyncRecord &record,
                   const TypedFolderMounts &previousMounts, StagingCoverage &coverage,
                   const decltype(StagingMedia::filesystemDevice) &readDevice) {
    QList<StagingScanEntry> entries;
    for (const auto &name : {u"Music"_s, u"Music Videos"_s}) {
        const auto files =
            scanTypedFolder(dir, name, rootDevice, record, previousMounts, coverage, readDevice);
        for (const auto &path : files) {
            const QFileInfo info(path);
            const auto relative = dir.relativeFilePath(path);
            const auto kind = mediaKindForStagingPath(relative);
            if (kind && !sidecarOrPlaylist(info))
                entries.append({info, relative, *kind});
        }
    }
    return entries;
}

} // namespace

QByteArray scanFingerprint(int fd, qint64 size, const FingerprintProgress &report) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 done = 0;
    const bool ok = streamRange(fd, 0, size, [&](QByteArrayView chunk) {
        hash.addData(chunk);
        done += chunk.size();
        return !report || report(done);
    });
    return ok ? hash.result() : QByteArray{};
}

std::optional<StagingSnapshot>
StagingFolder::scan(QString *error, const ReportScan &report, ItemOutcomes *outcomes,
                    StagingCoverage *coverage, const MediaProcess &process,
                    const NeedStagingFingerprint &needsHash,
                    const std::optional<QSet<QString>> &changedPaths) const {
    const auto device = readDevice(error);
    if (!device)
        return std::nullopt;
    std::error_code rootError;
    const auto rootDevice = filesystemDevice(m_root, rootError);
    if (rootDevice)
        std::filesystem::directory_iterator(QFile::encodeName(m_root).constData(), rootError);
    if (rootError) {
        fail(error, detail::localScanError(rootError));
        return std::nullopt;
    }
    const auto record = readLastSync(error);
    if (!record)
        return std::nullopt;
    const auto mounts = readLastSyncMounts(error);
    if (!mounts)
        return std::nullopt;
    StagingCoverage observed;
    const auto entries =
        stagingScanEntries(QDir(m_root), *rootDevice, *record, *mounts, observed,
                           m_media.filesystemDevice ? m_media.filesystemDevice : filesystemDevice);
    MediaScanCache cache(m_root, u"staging"_s);
    const auto toolKey = scanToolKey(m_media);
    StagingSnapshot result;
    ScanProgress progress{0, quint32(entries.size()), {}};
    for (const auto &[file, relative, kind] : entries) {
        const auto path = file.filePath();
        const OpenMediaGeneration opened(path, true);
        // The watcher's hint can only invalidate cached work. An empty hint
        // never substitutes for checking identity, and no hint is the full identity pass.
        const bool dirty = changedPaths && changedPaths->contains(relative);
        auto cached = opened.identity && !dirty ? cache.lookup(path, *opened.identity)
                                                : MediaScanCache::Record{};
        auto payload = QJsonDocument::fromJson(cached.inspection).object();
        progress.currentItem = file.fileName();
        const auto title = payload.value(u"tags"_s).toObject().value(u"title"_s).toString();
        if (!title.trimmed().isEmpty() && !isYouTubeVideoId(title))
            progress.currentItem = title;
        if (process.cancelled() || (report && !report(progress))) {
            fail(error, userReason(MediaFailure::Cancelled, MediaOperation::StagingScan));
            return std::nullopt;
        }
        const auto skip = [&](const QString &reason) {
            result.insert(relative, {{}, 0, 0, true, reason, true});
            if (outcomes)
                outcomes->skip(relative, path, file.completeBaseName(), reason);
        };
        if (!opened.identity) {
            skip(u"Cannot read staging media for fingerprinting"_s);
            ++progress.itemsDone;
            continue;
        }
        const auto size = opened.identity->size;
        const bool newHash =
            cached.fingerprint.isEmpty() && (!needsHash || needsHash(relative, size));
        bool keepScanning = true;
        const auto bytesBeforeHash = progress.bytesRead;
        if (newHash) {
            QElapsedTimer reportTimer;
            reportTimer.start();
            cached.fingerprint = m_media.fingerprint(opened.descriptor(), size, [&](qint64 bytes) {
                progress.bytesRead = bytesBeforeHash + quint64(bytes);
                keepScanning = !process.cancelled();
                if (keepScanning && report && reportTimer.elapsed() >= 100) {
                    keepScanning = report(progress);
                    reportTimer.restart();
                }
                return keepScanning;
            });
        }
        ++progress.itemsDone;
        if (process.cancelled() || !keepScanning) {
            fail(error, userReason(MediaFailure::Cancelled, MediaOperation::StagingScan));
            return std::nullopt;
        }
        if (newHash && cached.fingerprint.isEmpty()) {
            skip(u"Cannot read staging media for fingerprinting"_s);
            continue;
        }
        auto tags = detail::decodeScanTags(payload.value(u"tags"_s).toObject());
        bool hasCover = payload.value(u"hasCover"_s).toBool();
        auto thumbnail = payload.value(u"thumbnail"_s).toString();
        const auto sidecars = !hasCover && !m_media.artworkCache.isEmpty()
                                  ? artworkSidecarGeneration(path)
                                  : QString{};
        const bool artworkCached =
            payload.value(u"artworkCache"_s).toString() == m_media.artworkCache &&
            (thumbnail.isEmpty() || QFileInfo(thumbnail).isFile());
        auto probe =
            tags && artworkCached && !toolKey.isEmpty() &&
                    payload.value(u"tool"_s).toString() == toolKey &&
                    payload.value(u"compatibility"_s).isString() &&
                    payload.value(u"admission"_s).isString()
                ? detail::decodeProbeResult(payload.value(u"probe"_s).toObject(), path, size)
                : std::nullopt;
        const bool reusedInspection = probe.has_value();
        bool changedArtwork = false;
        QString compatibility, admission;
        if (reusedInspection) {
            compatibility = payload.value(u"compatibility"_s).toString();
            admission = payload.value(u"admission"_s).toString();
            if (!hasCover &&
                (thumbnail.isEmpty() || payload.value(u"sidecars"_s).toString() != sidecars)) {
                thumbnail = cacheArtworkThumbnail(
                    m_media.artworkCache,
                    readArtworkCover(path, kind, {}, process, m_media.artworkCache, &*probe),
                    process, path);
                if (artworkSidecarGeneration(path) == sidecars) {
                    payload.insert(u"sidecars"_s, sidecars);
                    payload.insert(u"thumbnail"_s, thumbnail);
                    cached.inspection = QJsonDocument(payload).toJson(QJsonDocument::Compact);
                    changedArtwork = true;
                }
            }
        } else {
            std::optional<MediaError> probeError;
            probe =
                m_media.readers.probe
                    ? readMediaProbe(m_media.readers, path, &probeError, process)
                    : probeWithDefaultCache(path, opened.descriptorPath(), &probeError, process);
            if (process.cancelled() ||
                (probeError && probeError->kind == MediaFailure::Cancelled)) {
                fail(error, userReason(MediaFailure::Cancelled, MediaOperation::StagingScan));
                return std::nullopt;
            }
            auto inspected = inspectStagingMedia(m_media, path, opened.descriptorPath(), kind, size,
                                                 std::move(*probe), probeError, toolKey, process);
            probe = std::move(inspected.probe);
            tags = std::move(inspected.tags);
            hasCover = inspected.hasCover;
            compatibility = inspected.compatibility;
            admission = inspected.admission;
            thumbnail = inspected.thumbnail;
            cached.inspection = inspected.payload;
        }
        if (!opened.unchanged()) {
            skip(u"Staging media changed while scanning"_s);
            continue;
        }
        result.insert(relative, {cached.fingerprint, quint64(size), probe->durationMs, true,
                                 admission.isEmpty() ? compatibility : admission, false, admission,
                                 probe->container, std::move(*probe), opened.identity->key(),
                                 std::move(*tags), thumbnail, hasCover || !thumbnail.isEmpty()});
        if (newHash || changedArtwork || (!reusedInspection && !cached.inspection.isEmpty()))
            cache.remember(path, *opened.identity, std::move(cached));
    }
    if (readDevice(error) != device || filesystemDevice(m_root, rootError) != rootDevice) {
        fail(error, u"Staging directory changed while scanning"_s);
        return std::nullopt;
    }
    if (coverage)
        *coverage = std::move(observed);
    progress.currentItem.clear();
    if (process.cancelled() || (report && !report(progress))) {
        fail(error, userReason(MediaFailure::Cancelled, MediaOperation::StagingScan));
        return std::nullopt;
    }
    cache.save();
    return result;
}

bool StagingFolder::fillFingerprints(StagingSnapshot &snapshot, const QStringList &paths,
                                     const MediaProcess &process) const {
    MediaScanCache cache(m_root, u"staging"_s);
    for (const auto &relative : paths) {
        if (process.cancelled())
            return false;
        auto item = snapshot.find(relative);
        if (item == snapshot.end() || !item->fingerprint.isEmpty())
            continue;
        const auto path = QDir(m_root).filePath(relative);
        const OpenMediaGeneration opened(path, true);
        if (!opened.identity || opened.identity->key() != item->generation)
            return false;
        auto record = cache.lookup(path, *opened.identity);
        if (record.fingerprint.isEmpty())
            record.fingerprint = m_media.fingerprint(opened.descriptor(), opened.identity->size,
                                                     [&](qint64) { return !process.cancelled(); });
        if (record.fingerprint.isEmpty() || !opened.unchanged())
            return false;
        item->fingerprint = record.fingerprint;
        cache.remember(path, *opened.identity, std::move(record));
    }
    if (process.cancelled())
        return false;
    cache.save();
    return true;
}

std::optional<QHash<QString, QByteArray>>
StagingFolder::scanDeviceFingerprints(const QString &mount, const QStringList &paths,
                                      const ReportDeviceScan &report,
                                      const MediaProcess &process) const {
    QHash<QString, QByteArray> fingerprints;
    if (paths.isEmpty())
        return fingerprints;
    MediaScanCache cache(m_root, u"device"_s);
    DeviceScanProgress progress{{0, quint32(paths.size()), {}}};
    if (report)
        report(progress);
    QList<quint64> sizes;
    sizes.reserve(paths.size());
    for (const auto &path : paths) {
        if (process.cancelled())
            return std::nullopt;
        const auto size = quint64(qMax<qint64>(0, QFileInfo(path).size()));
        sizes.append(size);
        progress.bytesTotal += size;
    }
    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = 0; i < paths.size(); ++i) {
        if (process.cancelled())
            return std::nullopt;
        const auto &path = paths[i];
        progress.files.currentItem = path;
        if (report)
            report(progress);
        const OpenMediaGeneration opened(path, true);
        if (const auto device = opened.deviceIdentity(mount)) {
            auto record = cache.lookup(*device);
            const bool miss = record.fingerprint.isEmpty();
            if (miss) {
                QElapsedTimer readTimer;
                readTimer.start();
                quint64 bytesRead = 0;
                record.fingerprint = m_media.fingerprint(
                    opened.descriptor(), opened.identity->size, [&](qint64 bytes) {
                        bytesRead = qMin(sizes[i], quint64(bytes));
                        if (report && timer.elapsed() >= 100) {
                            auto current = progress;
                            current.bytesDone += bytesRead;
                            current.bytesRead += bytesRead;
                            report(current);
                            timer.restart();
                        }
                        return !process.cancelled();
                    });
                progress.bytesRead += bytesRead;
                if (bytesRead)
                    progress.readNsecs += readTimer.nsecsElapsed();
            }
            if (!record.fingerprint.isEmpty() && opened.unchanged()) {
                fingerprints.insert(path, record.fingerprint);
                if (miss)
                    cache.remember(*device, std::move(record));
            }
        }
        ++progress.files.itemsDone;
        progress.bytesDone += sizes[i];
    }
    if (process.cancelled())
        return std::nullopt;
    progress.files.currentItem.clear();
    if (report)
        report(progress);
    cache.save();
    return fingerprints;
}

bool flushFilesystem(const QString &directory) {
    const int fd =
        ::open(QFile::encodeName(directory).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return false;
    const bool flushed = ::syncfs(fd) == 0;
    ::close(fd);
    return flushed;
}

bool StagingFolder::flushFiles(const QStringList &paths) const {
    QSet<quint64> flushed;
    for (const auto &path : paths) {
        const auto directory = QFileInfo(QDir(m_root).filePath(path)).path();
        std::error_code error;
        const auto device = filesystemDevice(directory, error);
        if (!device)
            return false;
        if (flushed.contains(*device))
            continue;
        if (!m_media.flush(directory))
            return false;
        flushed.insert(*device);
    }
    return true;
}

bool StagingFolder::isScannedFile(const QString &relativePath, const StagingItem &scanned) const {
    const OpenMediaGeneration file(QDir(m_root).filePath(relativePath), true);
    return file.identity && file.identity->key() == scanned.generation;
}

qint64 StagingFolder::availableBytes(MediaKind kind) const {
    const auto available = [](const QString &path) -> qint64 {
        struct statvfs info{};
        if (::statvfs(QFile::encodeName(path).constData(), &info) != 0)
            return -1;
        return qint64(info.f_bavail) * qint64(info.f_frsize);
    };
    const auto work = available(QDir(m_root).filePath(u".iput"_s));
    const auto typed =
        available(QDir(m_root).filePath(kind == MediaKind::Music ? u"Music"_s : u"Music Videos"_s));
    return typed < 0 ? work : work < 0 ? typed : std::min(work, typed);
}

void StagingFolder::rememberImports(const QList<ImportedFile> &files) const {
    MediaScanCache staged(m_root, u"staging"_s), device(m_root, u"device"_s);
    for (const auto &file : files) {
        if (!file.copy.generation.isEmpty())
            staged.remember(QDir(m_root).filePath(file.path), file.copy.generation,
                            {file.copy.fingerprint, file.copy.inspection});
        device.remember(file.source, {file.copy.fingerprint, {}});
    }
    staged.save();
    device.save();
}

void StagingFolder::rememberRefusals(const QList<RefusedTrack> &tracks) const {
    if (tracks.isEmpty())
        return;
    MediaScanCache device(m_root, u"device"_s);
    for (const auto &track : tracks)
        device.remember(track.source, {track.fingerprint,
                                       QJsonDocument(QJsonObject{{u"refusal"_s, track.reason},
                                                                 {u"kind"_s, int(track.kind)},
                                                                 {u"tool"_s, track.tool},
                                                                 {u"rules"_s, m_media.importRules}})
                                           .toJson(QJsonDocument::Compact)});
    device.save();
}

QHash<quint64, RefusedTrack>
StagingFolder::knownRefusals(const QList<DatabaseTrack> &tracks,
                             const QHash<quint64, MountedFileGeneration> &sources) const {
    QHash<quint64, RefusedTrack> refusals;
    const auto tool = scanToolKey(m_media);
    if (sources.isEmpty() || tool.isEmpty())
        return refusals;
    const MediaScanCache device(m_root, u"device"_s);
    for (const auto &track : tracks) {
        const auto source = sources.constFind(track.dbid);
        if (source == sources.cend())
            continue;
        const auto record = device.lookup(*source);
        const auto saved = QJsonDocument::fromJson(record.inspection).object();
        const auto reason = saved.value(u"refusal"_s).toString();
        if (record.fingerprint.isEmpty() || reason.isEmpty() ||
            saved.value(u"kind"_s).toInt(-1) != int(track.tags.kind) ||
            saved.value(u"tool"_s).toString() != tool ||
            saved.value(u"rules"_s).toInt(-1) != m_media.importRules)
            continue;
        refusals.insert(track.dbid, {*source, track.tags.kind, record.fingerprint, reason, tool});
    }
    return refusals;
}

void StagingFolder::removeUnfinishedImports() const {
    namespace fs = std::filesystem;
    if (!safeDirectory(m_root, u".iput"_s, false))
        return;
    // Exactly the names QTemporaryDir makes from "import-XXXXXX".
    static const QRegularExpression unfinished(u"\\Aimport-[A-Za-z]{6}\\z"_s);
    const QDir work(QDir(m_root).filePath(u".iput"_s));
    for (const auto &name : work.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const fs::path path(QFile::encodeName(work.filePath(name)).constData());
        std::error_code error;
        if (!unfinished.match(name).hasMatch() ||
            !fs::is_directory(fs::symlink_status(path, error)))
            continue;
        fs::remove_all(path, error); // Removes links inside, never their targets.
        if (error)
            qWarning().noquote() << "Cannot remove an unfinished import:" << work.filePath(name)
                                 << detail::localScanError(error);
    }
}

static QString verifiedDeviceMediaGeneration(const QString &mount, const QString &path) {
    const QFileInfo file(path);
    if (path.isEmpty() || file.canonicalFilePath() != path)
        return {};
    const OpenMediaGeneration opened(path, true);
    const auto device = opened.deviceIdentity(mount);
    return device && opened.unchanged() ? device->key() : QString{};
}

QString deviceCatalogGeneration(const QString &mount) {
    const auto database = verifiedDeviceMediaGeneration(mount, classicDatabasePath(mount));
    if (database.isEmpty())
        return {};
    const auto countsPath = classicPlayCountsPath(mount);
    const QFileInfo counts(countsPath);
    QString plays = u"missing"_s;
    if (counts.exists() || counts.isSymLink()) {
        if (counts.canonicalFilePath() != countsPath)
            return {};
        const OpenMediaGeneration opened(countsPath, true);
        if (!opened.identity)
            return {};
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!streamRange(opened.descriptor(), 0, opened.identity->size,
                         [&](QByteArrayView chunk) {
                             hash.addData(chunk);
                             return true;
                         }) ||
            !opened.unchanged())
            return {};
        plays = QString::fromLatin1(hash.result().toHex());
    }
    return u"catalog-v2:%1:plays:%2"_s.arg(database, plays);
}

std::optional<DeviceCatalog> StagingFolder::readDeviceCatalog(const QString &mount) const {
    const OpenMediaGeneration database(classicDatabasePath(mount), true);
    const auto generation = deviceCatalogGeneration(mount);
    if (generation.isEmpty())
        return std::nullopt;
    MediaScanCache cache(m_root, u"itunes"_s);
    const auto payload =
        QJsonDocument::fromJson(cache.lookup(u"catalog"_s, generation).inspection).object();
    if (!payload.value(u"tracks"_s).isArray() || !payload.value(u"playlists"_s).isArray())
        return std::nullopt;
    DeviceCatalog out{generation};
    out.dirty = false;
    const QDir root(mount);
    for (const auto &entry : payload.value(u"tracks"_s).toArray()) {
        const auto row = entry.toObject();
        const auto tags = detail::decodeScanTags(row.value(u"tags"_s).toObject());
        const auto id = row.value(u"id"_s).toString().toULongLong();
        const auto rel = row.value(u"path"_s).toString();
        if (!tags || !id || !rel.startsWith(u"iPod_Control/Music/"_s, Qt::CaseInsensitive) ||
            rel != QDir::cleanPath(rel) || rel.contains(u'\0'))
            return std::nullopt;
        const auto path = root.filePath(rel);
        auto generation = verifiedDeviceMediaGeneration(mount, path);
        const bool present = !generation.isEmpty();
        if (!present)
            return std::nullopt; // Resolve missing tracks again using libgpod's path rules.
        out.dirty |= generation != row.value(u"generation"_s).toString();
        out.tracks.append(DatabaseTrack{{path, {}, true},
                                        id,
                                        *tags,
                                        quint32(row.value(u"type"_s).toInteger()),
                                        row.value(u"duration"_s).toInteger(),
                                        row.value(u"size"_s).toInteger(),
                                        row.value(u"artwork"_s).toBool(),
                                        std::move(generation)});
    }
    for (const auto &entry : payload.value(u"playlists"_s).toArray()) {
        const auto row = entry.toObject();
        QList<quint64> ids;
        for (const auto &id : row.value(u"tracks"_s).toArray())
            ids.append(id.toString().toULongLong());
        out.playlists.append({row.value(u"id"_s).toString().toULongLong(),
                              row.value(u"name"_s).toString(), std::move(ids),
                              row.value(u"master"_s).toBool(), row.value(u"special"_s).toBool()});
    }
    return database.unchanged() && deviceCatalogGeneration(mount) == generation
               ? std::optional(std::move(out))
               : std::nullopt;
}

void StagingFolder::forgetDeviceCatalog() const {
    const auto path = statePath(m_root);
    if (!QFileInfo::exists(path))
        return;
    const SqliteStore db(path);
    if (!db.exec("DELETE FROM media_scan_v1 WHERE scope='itunes' AND path='catalog'"))
        qWarning().noquote() << "Cannot forget the cached iPod catalog:" << db.error();
}

void StagingFolder::saveDeviceCatalog(const QString &mount, const DeviceCatalog &catalog) const {
    if (!catalog.dirty)
        return;
    const OpenMediaGeneration database(classicDatabasePath(mount), true);
    const auto generation = deviceCatalogGeneration(mount);
    if (generation.isEmpty() || generation != catalog.generation)
        return;
    const QDir root(mount);
    QJsonArray tracks, playlists;
    for (const auto &track : catalog.tracks) {
        if (!track.filePresent)
            return; // A subsequent scan must be able to resolve a missing path from iTunesDB.
        const auto generation = verifiedDeviceMediaGeneration(mount, track.mediaPath);
        if (generation.isEmpty())
            return;
        tracks.append(QJsonObject{{u"id"_s, QString::number(track.dbid)},
                                  {u"path"_s, root.relativeFilePath(track.mediaPath)},
                                  {u"generation"_s, generation},
                                  {u"tags"_s, detail::encodeScanTags(track.tags)},
                                  {u"type"_s, qint64(track.mediaType)},
                                  {u"duration"_s, track.durationMs},
                                  {u"size"_s, track.sizeBytes},
                                  {u"artwork"_s, track.hasArtwork}});
    }
    for (const auto &list : catalog.playlists) {
        QJsonArray ids;
        for (const auto id : list.trackIds)
            ids.append(QString::number(id));
        playlists.append(QJsonObject{{u"id"_s, QString::number(list.id)},
                                     {u"name"_s, list.name},
                                     {u"tracks"_s, ids},
                                     {u"master"_s, list.master},
                                     {u"special"_s, list.special}});
    }
    if (!database.unchanged() || deviceCatalogGeneration(mount) != generation)
        return;
    MediaScanCache cache(m_root, u"itunes"_s);
    cache.remember(u"catalog"_s, generation,
                   {{},
                    QJsonDocument(QJsonObject{{u"tracks"_s, tracks}, {u"playlists"_s, playlists}})
                        .toJson(QJsonDocument::Compact)});
    cache.save();
}

QString StagingFolder::deviceTrackThumbnail(const QString &mount, const QString &path,
                                            MediaKind kind, const MediaProcess &process) const {
    if (path.isEmpty() || m_media.artworkCache.isEmpty() || process.cancelled())
        return {};
    const OpenMediaGeneration opened(path, true);
    const auto device = opened.deviceIdentity(mount);
    if (!device)
        return {};
    const auto sidecars = artworkSidecarGeneration(path, mount);
    MediaScanCache cache(m_root, u"device-artwork"_s);
    const auto key = QString::number(int(kind)) + u':' + device->path;
    const auto cached =
        QJsonDocument::fromJson(cache.lookup(key, device->key()).inspection).object();
    auto thumbnail = cached.value(u"thumbnail"_s).toString();
    if (cached.value(u"sidecars"_s).toString() == sidecars &&
        cached.value(u"cache"_s).toString() == m_media.artworkCache && !thumbnail.isEmpty() &&
        (thumbnail.isEmpty() || QFileInfo(thumbnail).isFile()) && opened.unchanged())
        return thumbnail;
    const auto metadata = readTags(path);
    thumbnail = cacheArtworkThumbnail(m_media.artworkCache,
                                      readArtworkCover(path, kind,
                                                       metadata ? metadata->cover : QByteArray{},
                                                       process, m_media.artworkCache),
                                      process, path);
    if (!process.cancelled() && opened.unchanged() &&
        artworkSidecarGeneration(path, mount) == sidecars) {
        const QJsonObject payload{{u"thumbnail"_s, thumbnail},
                                  {u"sidecars"_s, sidecars},
                                  {u"cache"_s, m_media.artworkCache}};
        cache.remember(key, device->key(),
                       {{}, QJsonDocument(payload).toJson(QJsonDocument::Compact)});
        cache.save();
    }
    return thumbnail;
}

std::optional<QList<LibraryPlaylist>>
StagingFolder::scanPlaylists(QString *error, ItemOutcomes *outcomes, ItemOutcomes *entrySkips,
                             bool requireReadable, UncertainStagingRegions *regions,
                             const QSet<QString> &linkedPaths) const {
    if (!readDevice(error))
        return std::nullopt;
    const QFileInfo folder(QDir(m_root).filePath(u"Playlists"_s));
    if (safeDirectory(m_root, {}, false) && !folder.exists() && !folder.isSymLink())
        return QList<LibraryPlaylist>();
    std::optional<QStringList> files;
    if (regions && !requireReadable) {
        if (folder.isSymLink()) {
            regions->append(detail::symlinkRegion(u"Playlists"_s));
            files.emplace();
        } else {
            files = detail::listCoveredLocalFiles(QDir(m_root), u"Playlists"_s, *regions);
        }
    } else if (safeDirectory(m_root, u"Playlists"_s, false)) {
        files = detail::listLocalFiles(folder.absoluteFilePath());
    }
    if (!files) {
        fail(error, u"Cannot list staging playlists"_s);
        return std::nullopt;
    }
    QList<LibraryPlaylist> result;
    MediaScanCache cache(m_root, u"playlist"_s);
    for (const auto &path : *files) {
        const QFileInfo info(path);
        const auto relative = QDir(m_root).relativeFilePath(path);
        if (!isStagingPlaylistPath(relative))
            continue;
        const OpenMediaGeneration opened(path, true);
        auto cached =
            opened.identity ? cache.lookup(path, *opened.identity) : MediaScanCache::Record{};
        const bool miss = !opened.identity ||
                          cached.inspection.size() != opened.identity->size + 1 ||
                          !cached.inspection.startsWith('1');
        auto input = !miss ? BoundedRead{cached.inspection.mid(1)}
                     : opened.identity
                         ? readPlaylistBytes(opened.descriptorPath())
                         : BoundedRead{{}, BoundedReadError::Io, u"Cannot open %1"_s.arg(path)};
        if (input && !opened.unchanged())
            input = {{}, BoundedReadError::Io, u"Playlist changed while scanning: %1"_s.arg(path)};
        if (!input) {
            // A caller that might change playlists must account for uncertainty.
            if (!outcomes || requireReadable) {
                fail(error, input.message);
                return std::nullopt;
            }
            const auto reason =
                input.error == BoundedReadError::TooLarge ? u"TooLarge"_s : QString{};
            outcomes->skip(QDir(m_root).relativeFilePath(path), path, info.completeBaseName(),
                           input.message, {}, reason);
            continue;
        }
        const bool needsHash = linkedPaths.contains(relative) && cached.fingerprint.isEmpty();
        if (needsHash)
            cached.fingerprint = QCryptographicHash::hash(input.bytes, QCryptographicHash::Sha256);
        const auto hash = cached.fingerprint;
        if (miss || needsHash) {
            if (miss)
                cached.inspection = QByteArray("1") + input.bytes;
            cache.remember(path, *opened.identity, std::move(cached));
            cache.save(); // Bound pending playlist data to one playlist at a time.
        }
        const auto parsed = parseM3u8(input.bytes, info.absolutePath());
        for (const auto &issue : parsed.issues) {
            const auto classification = classifyPlaylistEntry(playlistIssueEvidence(issue.kind));
            auto *collected =
                classification == PlaylistEntryClass::Uncertain ? outcomes : entrySkips;
            if (collected)
                collected->skip(
                    QDir(m_root).relativeFilePath(path), path, info.completeBaseName(),
                    u"Skipped playlist entry on line %1: %2"_s.arg(issue.line).arg(issue.spelling));
        }
        if (isLocalPlaylist(parsed))
            result.append(LibraryPlaylist{
                .path = path, .content = parsed, .available = true, .fingerprint = hash});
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
        fail(error,
             deviceFailure(DeviceFailure::FileUnavailable, file.errorString(), file.fileName()));
        return std::nullopt;
    }
    QTemporaryDir work(lists.filePath(u".iput-playlist-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, deviceFailure(DeviceFailure::FileUnavailable, work.errorString(), m_root));
        return std::nullopt;
    }
    QFile file(work.filePath(u"playlist.m3u8"_s));
    if (!file.open(QIODevice::WriteOnly) || file.write(*content) != content->size() ||
        !file.flush()) {
        fail(error,
             deviceFailure(DeviceFailure::FileUnavailable, file.errorString(), file.fileName()));
        return std::nullopt;
    }
    file.close();
    return renameNewFile(file.fileName(), destination, error) ? std::optional(relative)
                                                              : std::nullopt;
}

bool StagingFolder::containsItem(const QString &relativePath) const {
    return !existingItem(m_root, relativePath, nullptr).isEmpty();
}

namespace {

struct PlaylistOccurrence {
    QString id;
    QByteArray bytes;
    QString sourceId; // Stable spelling identity, independent of present media.
};

struct PlaylistDocumentBytes {
    QByteArray original, header, tail, ending;
    QList<PlaylistOccurrence> occurrences;
};

// Pin every directory component without following links. Publication uses this
// descriptor, not a pathname that can be redirected between validation and rename.
class PlaylistDirectory {
public:
    PlaylistDirectory(const QString &root, const QString &relative) {
        m_fd = ::open(QFile::encodeName(root).constData(),
                      O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        for (const auto &part : relative.split(u'/', Qt::SkipEmptyParts)) {
            if (m_fd < 0)
                break;
            const int next = part.startsWith(u'.') || part.contains(u'\0')
                                 ? -1
                                 : ::openat(m_fd, QFile::encodeName(part).constData(),
                                            O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            ::close(m_fd);
            m_fd = next;
        }
    }
    ~PlaylistDirectory() {
        if (m_fd >= 0)
            ::close(m_fd);
    }
    PlaylistDirectory(const PlaylistDirectory &) = delete;
    PlaylistDirectory &operator=(const PlaylistDirectory &) = delete;
    bool matches(const QString &directory) const {
        struct stat pinned{}, current{};
        return m_fd >= 0 && ::fstat(m_fd, &pinned) == 0 &&
               ::stat(QFile::encodeName(directory).constData(), &current) == 0 &&
               pinned.st_dev == current.st_dev && pinned.st_ino == current.st_ino;
    }
    QString filePath(const QString &name) const {
        return m_fd < 0 ? QString{} : u"/proc/%1/fd/%2/%3"_s.arg(::getpid()).arg(m_fd).arg(name);
    }

private:
    int m_fd = -1;
};

QString playlistRevision(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

std::optional<PlaylistDocumentBytes> readPlaylistDocument(const QString &root, const QString &id,
                                                          QString *error) {
    if (!isStagingPlaylistPath(id) || existingItem(root, id, error).isEmpty()) {
        fail(error, u"Playlist not found in this iPod folder. Reload the playlist list."_s);
        return std::nullopt;
    }
    const auto path = QDir(root).filePath(id);
    const PlaylistDirectory directory(root, parentPart(id));
    const auto pinned = directory.filePath(QFileInfo(id).fileName());
    const OpenMediaGeneration opened(pinned, true);
    const auto input = opened.identity ? readPlaylistBytes(opened.descriptorPath()) : BoundedRead{};
    if (!opened.identity || !input || !opened.unchanged() ||
        !directory.matches(QFileInfo(path).absolutePath())) {
        fail(error, u"Cannot read this playlist. Check the file and reload it."_s);
        return std::nullopt;
    }
    const auto parsed = parseM3u8(input.bytes, QFileInfo(path).absolutePath());
    if (!parsed.issues.isEmpty()) {
        fail(error,
             u"This playlist has unsupported or damaged contents and cannot be edited safely."_s);
        return std::nullopt;
    }
    PlaylistDocumentBytes doc;
    doc.original = input.bytes;
    doc.ending = input.bytes.contains("\r\n") ? QByteArray("\r\n") : QByteArray("\n");
    const bool bom = input.bytes.startsWith("\xef\xbb\xbf");
    if (bom)
        doc.header = input.bytes.first(3);
    auto lines = (bom ? input.bytes.mid(3) : input.bytes).split('\n');
    QByteArray pending;
    qsizetype occurrence = 0;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        auto line = lines[i];
        if (i + 1 < lines.size())
            line += '\n';
        const auto content = lines[i].startsWith("\xef\xbb\xbf") ? lines[i].mid(3) : lines[i];
        if (occurrence < parsed.entries.size() && parsed.entries[occurrence].line == i + 1) {
            const auto &entry = parsed.entries[occurrence];
            const auto relative = QDir(root).relativeFilePath(QDir::cleanPath(entry.localPath));
            // Never stat a foreign path or a link. Unresolved local lines stay opaque.
            const auto sourceId = mediaKindForStagingPath(relative) && !relative.contains(u'\n') &&
                                          !relative.contains(u'\r')
                                      ? relative
                                      : QString{};
            const auto member =
                !sourceId.isEmpty() && !existingMedia(root, relative, nullptr).isEmpty()
                    ? relative
                    : u"missing:%1"_s.arg(occurrence);
            doc.occurrences.append({member, pending + line, sourceId});
            pending.clear();
            ++occurrence;
        } else if (occurrence == 0 && !content.startsWith("#EXTINF:") && pending.isEmpty()) {
            doc.header += line;
        } else {
            pending += line;
        }
    }
    doc.tail = pending;
    return doc;
}

bool validPlaylistName(const QString &name) {
    return name.isValidUtf16() && !name.isEmpty() &&
           stagingPlaylistPath(name, {}) == u"Playlists/"_s + name + u".m3u8"_s;
}

bool playlistTargetAvailable(const QString &root, const QString &target, const QString &source,
                             QString *error) {
    StagingNameAllocator names(root);
    return (names.loadParent(target) && !names.occupied(target, source)) ||
           fail(error, u"A file with this playlist name already exists. Choose another name."_s);
}

std::optional<QHash<QString, qsizetype>>
reservePlaylistOccurrences(const QStringList &entries, qsizetype count, QString *error) {
    QHash<QString, qsizetype> reserved;
    for (const auto &id : entries) {
        if (!id.startsWith(u"missing:"_s))
            continue;
        bool valid = false;
        const auto index = id.mid(8).toLongLong(&valid);
        if (!valid || index < 0 || index >= count || id != u"missing:%1"_s.arg(index) ||
            reserved.contains(id)) {
            fail(error,
                 u"A preserved playlist occurrence is invalid or repeated. Reload the playlist."_s);
            return std::nullopt;
        }
        reserved.insert(id, qsizetype(index));
    }
    return reserved;
}

std::optional<QByteArray> editedPlaylistBytes(const QString &root, const QString &target,
                                              const PlaylistDocumentBytes &doc,
                                              const QStringList &entries, QString *error) {
    QByteArray result = doc.header;
    const auto ending = doc.ending.isEmpty() ? QByteArray("\n") : doc.ending;
    if (doc.original.isEmpty())
        result = "#EXTM3U" + ending;
    const auto references = reservePlaylistOccurrences(entries, doc.occurrences.size(), error);
    if (!references)
        return std::nullopt;
    QList<bool> reserved(doc.occurrences.size(), false);
    for (const auto index : *references)
        reserved[index] = true;
    QList<bool> used(doc.occurrences.size(), false);
    QHash<QString, QList<qsizetype>> byId;
    QHash<QString, qsizetype> next;
    for (qsizetype i = 0; i < doc.occurrences.size(); ++i) {
        if (!doc.occurrences[i].sourceId.isEmpty())
            byId[doc.occurrences[i].sourceId].append(i);
    }
    const QDir parent(QFileInfo(QDir(root).filePath(target)).absolutePath());
    for (const auto &id : entries) {
        const auto originals = byId.constFind(id);
        const auto reference = references->constFind(id);
        auto &occurrence = next[id];
        while (originals != byId.cend() && occurrence < originals->size() &&
               (used[originals->at(occurrence)] || reserved[originals->at(occurrence)]))
            ++occurrence;
        const auto match = reference != references->cend() ? reference.value()
                           : originals != byId.cend() && occurrence < originals->size()
                               ? originals->at(occurrence++)
                               : -1;
        QByteArray bytes;
        if (match >= 0) {
            used[match] = true;
            bytes = doc.occurrences[match].bytes;
        } else {
            const auto path = existingMedia(root, id, error);
            if (path.isEmpty() || sidecarOrPlaylist(QFileInfo(path)) || id.contains(u'\n') ||
                id.contains(u'\r') || !id.isValidUtf16()) {
                fail(
                    error,
                    u"A new playlist entry is unavailable in this iPod folder. Reload the tracks."_s);
                return std::nullopt;
            }
            bytes = parent.relativeFilePath(path).toUtf8() + ending;
        }
        if (!result.isEmpty() && !result.endsWith('\n'))
            result += ending;
        if (result.size() + bytes.size() > InputBudget::playlist) {
            fail(error, u"This playlist is too large to save safely."_s);
            return std::nullopt;
        }
        result += bytes;
    }
    // Preserve comments even when their occurrence was removed; never retain its EXTINF.
    for (qsizetype i = 0; i < used.size(); ++i) {
        if (used[i])
            continue;
        for (auto line : doc.occurrences[i].bytes.split('\n')) {
            if (line.startsWith('#') && !line.startsWith("#EXTINF:")) {
                if (!result.isEmpty() && !result.endsWith('\n'))
                    result += ending;
                result += line + '\n';
            }
        }
    }
    if (!doc.tail.isEmpty() && !result.isEmpty() && !result.endsWith('\n'))
        result += ending;
    result += doc.tail;
    if (result.size() > InputBudget::playlist) {
        fail(error, u"This playlist is too large to save safely."_s);
        return std::nullopt;
    }
    return result;
}

} // namespace

std::optional<StagedPlaylistDocument> StagingFolder::getPlaylist(const QString &id,
                                                                 QString *error) const {
    const auto device = readDevice(error);
    if (!device)
        return std::nullopt;
    const auto doc = readPlaylistDocument(m_root, id, error);
    if (!doc)
        return std::nullopt;
    if (readDevice(error) != device) {
        fail(error, u"The staging folder identity changed. Reload this iPod before editing."_s);
        return std::nullopt;
    }
    StagedPlaylistDocument result{
        id, QFileInfo(id).completeBaseName(), playlistRevision(doc->original), {}};
    for (const auto &entry : doc->occurrences)
        result.entries.append(entry.id);
    return result;
}

std::optional<QString>
StagingFolder::savePlaylist(const QString &id, const QString &revision, const QString &name,
                            const QStringList &entries, QString *error,
                            const std::function<bool()> &beginPublication) const {
    const auto device = readDevice(error);
    if (!device || !validPlaylistName(name) || id.isEmpty() != revision.isEmpty()) {
        fail(error,
             u"Choose a valid playlist name and reload an existing playlist before saving."_s);
        return std::nullopt;
    }
    PlaylistDocumentBytes doc;
    if (!id.isEmpty()) {
        const auto read = readPlaylistDocument(m_root, id, error);
        if (!read)
            return std::nullopt;
        doc = *read;
        if (playlistRevision(doc.original) != revision) {
            fail(
                error,
                u"This playlist changed since it was opened. Reload it before saving; your draft is unchanged."_s);
            return std::nullopt;
        }
    }
    const auto parent = id.isEmpty() ? u"Playlists"_s : parentPart(id);
    const auto target = parent + u'/' + name + u".m3u8"_s;
    if (!safeDirectory(m_root, parent, true) || !playlistTargetAvailable(m_root, target, id, error))
        return std::nullopt;
    const auto content = editedPlaylistBytes(m_root, target, doc, entries, error);
    if (!content)
        return std::nullopt;
    const QDir root(m_root);
    const PlaylistDirectory directory(m_root, parent);
    if (!directory.matches(root.filePath(parent))) {
        fail(error, u"Cannot open a safe playlist directory. Reload the iPod folder."_s);
        return std::nullopt;
    }
    QTemporaryFile work(directory.filePath(u".iput-playlist-XXXXXX"_s));
    if (!work.open() || work.write(*content) != content->size() || !work.flush()) {
        fail(error, u"Cannot prepare the playlist. Check free space and folder permissions."_s);
        return std::nullopt;
    }
    work.close();
    if (beginPublication && !beginPublication()) {
        fail(error, u"Playlist save cancelled."_s);
        return std::nullopt;
    }
    // Check the original and every destination again immediately before publication.
    if (readDevice(error) != device) {
        fail(error, u"The staging folder identity changed. Reload this iPod before editing."_s);
        return std::nullopt;
    }
    if (!safeDirectory(m_root, parent, false) || !directory.matches(root.filePath(parent)) ||
        !playlistTargetAvailable(m_root, target, id, error))
        return std::nullopt;
    if (!id.isEmpty()) {
        const auto current = readPlaylistDocument(m_root, id, error);
        if (!current || current->original != doc.original) {
            fail(error, u"The playlist changed while saving. Reload it before trying again."_s);
            return std::nullopt;
        }
    }
    if (editedPlaylistBytes(m_root, target, doc, entries, error) != content)
        return std::nullopt;
    const auto destination = directory.filePath(QFileInfo(target).fileName());
    const auto recovery = root.filePath(parent + u'/' + QFileInfo(work.fileName()).fileName());
    if (id.isEmpty()) {
        if (!renameNewFile(work.fileName(), destination, error))
            return std::nullopt;
    } else {
        const auto source = directory.filePath(QFileInfo(id).fileName());
        if (!exchangeFiles(work.fileName(), source, error))
            return std::nullopt;
        const OpenMediaGeneration displacedFile(work.fileName(), true);
        const auto displaced = displacedFile.identity
                                   ? readPlaylistBytes(displacedFile.descriptorPath())
                                   : BoundedRead{};
        if (!displacedFile.identity || !displaced || !displacedFile.unchanged() ||
            displaced.bytes != doc.original) {
            if (!exchangeFiles(work.fileName(), source, nullptr)) {
                work.setAutoRemove(false);
                fail(
                    error,
                    u"Cannot restore the changed playlist. Its displaced contents are preserved at %1."_s
                        .arg(recovery));
            } else {
                fail(
                    error,
                    u"The playlist changed during publication. It was restored; reload before saving."_s);
            }
            return std::nullopt;
        }
        if (target != id && !renameNewFile(source, destination, error)) {
            if (!exchangeFiles(work.fileName(), source, nullptr)) {
                work.setAutoRemove(false);
                fail(
                    error,
                    u"Cannot restore the original playlist. Original contents are preserved at %1."_s
                        .arg(recovery));
            }
            return std::nullopt;
        }
    }
    return target;
}

std::optional<QString> StagingFolder::stageFromLibrary(const LibraryItem &item,
                                                       const StageOptions &options, QString *error,
                                                       StagingNameAllocator *batch,
                                                       QString *recipe) const {
    if (recipe)
        recipe->clear();
    if (!readDevice(error))
        return std::nullopt;
    if (!item.available ||
        (item.kind != LibraryKind::Music && item.kind != LibraryKind::MusicVideo) ||
        isCancelled(options)) {
        fail(error, u"Item is offline, unsupported or staging was cancelled"_s);
        return std::nullopt;
    }
    const auto source = absolute(item.path);
    const auto byteProgress = [&](const QString &file) -> ReportReadBytes {
        if (!options.fileProgress)
            return {};
        return [&, total = quint64(qMax<qint64>(0, QFileInfo(file).size())), done = quint64(0)](
                   quint64 chunk) mutable { options.fileProgress(done += chunk, total); };
    };
    const MediaProcess process{options.conversion.cancel, options.conversion.runner,
                               options.reportDiagnostic};
    std::optional<MediaError> probeError;
    auto probe = readMediaProbe(m_media.readers, source, &probeError, process);
    if (probeError) {
        fail(error, userReason(probeError->kind, MediaOperation::Inspect));
        return std::nullopt;
    }
    probe.inputPath = source;
    const auto hash = sha256FileProgress(source, byteProgress(source));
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
    QTemporaryDir artWork(QDir(m_root).filePath(u".iput/art-XXXXXX"_s));
    if (!artWork.isValid()) {
        fail(error, deviceFailure(DeviceFailure::FileUnavailable, artWork.errorString(), m_root));
        return std::nullopt;
    }
    auto originals = item.tags;
    originals.kind = kind;
    const auto embedded = m_media.readers.tags(source, probe.container);
    if (embedded) {
        // Older library indexes have no genre/provenance; get them from the unchanged source.
        originals.genre = embedded->tags.genre;
        originals.fromYouTube = embedded->tags.fromYouTube;
        if (embedded->tags.title.isEmpty() &&
            originals.title == QFileInfo(source).completeBaseName())
            originals.title.clear();
    }
    std::optional<MediaError> artworkError;
    const auto cover =
        chooseCover(probe, kind, artWork.path(), embedded ? embedded->cover : QByteArray(),
                    options.coverNormalizer, process, artworkError, nullptr, m_media.artworkCache);
    if (kind == MediaKind::MusicVideo && cover.isEmpty()) {
        fail(error, userReason(artworkError ? artworkError->kind : MediaFailure::ArtworkFailed,
                               MediaOperation::Inspect));
        return std::nullopt;
    }
    const auto tags =
        DeterministicCleanup().propose({originals, source, options.artistAliases, cover}).tags;
    StagingNameAllocator local(m_root);
    auto &names = batch ? *batch : local;
    const auto convertedFormat = kind == MediaKind::Music && action == StageAction::Convert
                                     ? std::optional{options.audioFormat}
                                     : std::nullopt;
    auto relative =
        targetFor(names, m_root, tags, false, error, probe, {}, nullptr, {}, {}, convertedFormat);
    if (!relative)
        return std::nullopt;
    const auto destination = QDir(m_root).filePath(relative->relative);
    QTemporaryDir work(QFileInfo(destination).absoluteDir().filePath(u".iput-stage-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, deviceFailure(DeviceFailure::FileUnavailable, work.errorString(), m_root));
        return std::nullopt;
    }
    const auto path = work.filePath(u"media."_s + QFileInfo(destination).suffix());
    if (action == StageAction::Copy) {
        if (reflinkOrCopy(source, path, false, nullptr, byteProgress(source)) ==
                CopyResult::Failed ||
            sha256FileProgress(path, byteProgress(path)) != hash) {
            fail(error, u"Cannot copy the verified source"_s);
            return std::nullopt;
        }
    } else {
        if (options.converting)
            options.converting(relative->relative);
        if (!convertToWork(probe, hash, path, options, error, recipe))
            return std::nullopt;
        if (options.conversionEnded)
            options.conversionEnded();
    }
    const ArtworkIntent artwork{cover.isEmpty() ? ArtworkIntent::Remove : ArtworkIntent::Replace,
                                cover};
    if (!writeAndVerify(path, tags, artwork, m_media, error, process))
        return std::nullopt;
    if (isCancelled(options) || sha256FileProgress(source, byteProgress(source)) != hash) {
        fail(error, u"Staging cancelled or source changed"_s);
        return std::nullopt;
    }
    do {
        if (!publicationAllowed(isCancelled(options), error))
            return std::nullopt;
        int failure = 0;
        if (renameNewFile(path, QDir(m_root).filePath(relative->relative), error, &failure)) {
            relative->finish(true);
            return relative->relative;
        }
        relative->finish(false);
        if (!refreshPublishConflict(names, relative->relative, failure))
            return std::nullopt;
        if (sha256FileProgress(source, byteProgress(source)) != hash) {
            fail(error, u"Source changed since the library scan; rescan before staging"_s);
            return std::nullopt;
        }
        relative = targetFor(names, m_root, tags, false, error, probe, {}, nullptr, {}, {},
                             convertedFormat);
    } while (relative);
    return std::nullopt;
}

std::optional<DerivedRecipes> StagingFolder::derivedRecipes(const LibraryItem &item,
                                                            const StageOptions &options,
                                                            QString *error) const {
    if (!item.available || item.kind != LibraryKind::MusicVideo || item.contentHash.size() != 32) {
        fail(error, u"Item is offline or not a music video"_s);
        return std::nullopt;
    }
    const auto source = absolute(item.path);
    const MediaProcess process{options.conversion.cancel, options.conversion.runner,
                               options.reportDiagnostic};
    std::optional<MediaError> probeError;
    auto probe = readMediaProbe(m_media.readers, source, &probeError, process);
    if (probeError) {
        fail(error, userReason(probeError->kind, MediaOperation::Inspect));
        return std::nullopt;
    }
    probe.inputPath = source;
    if (decideStagingAction(probe, MediaKind::MusicVideo) != StageAction::Convert)
        return DerivedRecipes{};
    const auto choice = chooseConversion(probe, item.contentHash, options.framing, process);
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    if (!choice || !video) {
        fail(error, u"Conversion cancelled"_s);
        return std::nullopt;
    }
    return DerivedRecipes{derivedRecipe(choice->framing, choice->picture),
                          derivedRecipe(chooseFraming(*video, options.framing), std::nullopt)};
}

std::optional<QByteArray> StagingFolder::reconvertStagedItem(const LibraryItem &item,
                                                             const QString &relativePath,
                                                             const QByteArray &fingerprint,
                                                             const StageOptions &options,
                                                             QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    if (!item.available || item.kind != LibraryKind::MusicVideo || isCancelled(options) ||
        mediaKindForStagingPath(relativePath) != MediaKind::MusicVideo) {
        fail(error, u"Item is offline, unsupported or staging was cancelled"_s);
        return std::nullopt;
    }
    const auto staged = existingMedia(m_root, relativePath, error);
    if (staged.isEmpty())
        return std::nullopt;
    const auto source = absolute(item.path);
    const MediaProcess process{options.conversion.cancel, options.conversion.runner,
                               options.reportDiagnostic};
    std::optional<MediaError> probeError;
    auto probe = readMediaProbe(m_media.readers, source, &probeError, process);
    if (probeError) {
        fail(error, userReason(probeError->kind, MediaOperation::Inspect));
        return std::nullopt;
    }
    probe.inputPath = source;
    const auto hash = sha256File(source);
    if (hash.isEmpty() || hash != item.contentHash) {
        fail(error, u"Source changed since the library scan; rescan before staging"_s);
        return std::nullopt;
    }
    if (decideStagingAction(probe, MediaKind::MusicVideo) != StageAction::Convert) {
        fail(error, u"The source is not converted for the iPod"_s);
        return std::nullopt;
    }
    if (sha256File(staged) != fingerprint) {
        fail(error, u"Staging file changed since it was staged"_s);
        return std::nullopt;
    }
    // The new copy keeps what the staged copy shows: its tags, edits and artwork.
    auto stagedProbe = readMediaProbe(m_media.readers, staged, &probeError, process);
    const auto read =
        probeError ? std::nullopt : m_media.readers.tags(staged, stagedProbe.container);
    if (!read) {
        fail(error, u"Cannot read staging media tags"_s);
        return std::nullopt;
    }
    auto tags = read->tags;
    tags.kind = MediaKind::MusicVideo;
    QTemporaryDir work(QFileInfo(staged).absoluteDir().filePath(u".iput-stage-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, deviceFailure(DeviceFailure::FileUnavailable, work.errorString(), m_root));
        return std::nullopt;
    }
    const auto path = work.filePath(u"media."_s + QFileInfo(staged).suffix());
    if (!convertToWork(probe, hash, path, options, error))
        return std::nullopt;
    std::optional<MediaError> artworkError;
    const auto cover = read->cover.isEmpty()
                           ? chooseCover(stagedProbe, MediaKind::MusicVideo, work.path(), {},
                                         options.coverNormalizer, process, artworkError, nullptr,
                                         m_media.artworkCache)
                           : read->cover;
    const ArtworkIntent artwork{cover.isEmpty() ? ArtworkIntent::Remove : ArtworkIntent::Replace,
                                cover};
    if (!writeAndVerify(path, tags, artwork, m_media, error, process))
        return std::nullopt;
    const auto updated = sha256File(path);
    if (isCancelled(options) || updated.isEmpty() || sha256File(source) != hash) {
        fail(error, u"Staging cancelled or source changed"_s);
        return std::nullopt;
    }
    // Swap in place only if the staged copy is unchanged; the old copy leaves with work.
    if (sha256File(staged) != fingerprint) {
        fail(error, u"Staging file changed during the conversion"_s);
        return std::nullopt;
    }
    if (!exchangeFiles(path, staged, error))
        return std::nullopt;
    return updated;
}

std::optional<StagedItemChange>
StagingFolder::cleanUpStagedItem(const QString &relativePath, const ArtistAliases &aliases,
                                 const CoverNormalizer &normalizer, QString *error,
                                 StagingNameAllocator *batch, const MediaProcess &process) const {
    return rewriteStagedItem(relativePath, aliases, nullptr, normalizer, error, batch, process);
}

std::optional<StagedItemChange>
StagingFolder::editStagedItem(const QString &relativePath, const StagedItemEdits &edits,
                              const CoverNormalizer &normalizer, QString *error,
                              StagingNameAllocator *batch, const MediaProcess &process) const {
    return rewriteStagedItem(relativePath, {}, &edits, normalizer, error, batch, process);
}

std::optional<StagedItemChange>
StagingFolder::rewriteStagedItem(const QString &relativePath, const ArtistAliases &aliases,
                                 const StagedItemEdits *edits, const CoverNormalizer &normalizer,
                                 QString *error, StagingNameAllocator *batch,
                                 const MediaProcess &process) const {
    const auto device = readDevice(error);
    if (!device)
        return std::nullopt;
    const auto source = existingMedia(m_root, relativePath, error);
    if (source.isEmpty())
        return std::nullopt;
    const auto fingerprint = sha256File(source);
    std::optional<MediaError> probeError;
    auto probe = readMediaProbe(m_media.readers, source, &probeError, process);
    if (probeError) {
        fail(error, userReason(probeError->kind, MediaOperation::Inspect));
        return std::nullopt;
    }
    probe.inputPath = source;
    const auto kind = *mediaKindForStagingPath(relativePath);
    auto read = m_media.readers.tags(source, probe.container);
    if (fingerprint.isEmpty() || !read ||
        (kind == MediaKind::Music ? !musicAudioFormat(probe).format
                                  : probe.container != Container::Mp4)) {
        fail(error, u"Cannot read staging media tags"_s);
        return std::nullopt;
    }
    auto tags = read->tags;
    tags.kind = kind;
    const auto previous = readLastSync(error);
    if (!previous)
        return std::nullopt;
    QTemporaryDir work(QFileInfo(source).absoluteDir().filePath(u".iput-edit-XXXXXX"_s));
    if (!work.isValid()) {
        fail(error, deviceFailure(DeviceFailure::FileUnavailable, work.errorString(), m_root));
        return std::nullopt;
    }
    ArtworkIntent artwork;
    std::optional<MediaError> artworkError;
    if (edits) {
        applyStagedItemEdits(tags, *edits);
        if (!edits->coverPath.isEmpty()) {
            QByteArray cover;
            const QFileInfo info(edits->coverPath);
            QFile file(edits->coverPath);
            constexpr qint64 maxCover = 16 * 1024 * 1024;
            if (info.isAbsolute() && info.isFile() && file.open(QIODevice::ReadOnly) &&
                file.size() <= maxCover) {
                cover = normalizedCover(file.read(maxCover + 1), kind, work.path(), normalizer,
                                        process, edits->coverPath, artworkError);
            } else {
                cover.clear();
            }
            if (cover.isEmpty()) {
                fail(error,
                     userReason(artworkError ? artworkError->kind : MediaFailure::ArtworkFailed,
                                MediaOperation::Artwork));
                return std::nullopt;
            }
            artwork = {ArtworkIntent::Replace, cover};
        }
    } else {
        const auto proposal = DeterministicCleanup().propose({tags, source, aliases, read->cover});
        tags = proposal.tags;
        bool normalizationFailed = false;
        const auto cover =
            chooseCover(probe, kind, work.path(), proposal.cover, normalizer, process, artworkError,
                        &normalizationFailed, m_media.artworkCache);
        if (process.cancelled() ||
            (artworkError && artworkError->kind == MediaFailure::MissingTool)) {
            fail(error, userReason(process.cancelled() ? MediaFailure::Cancelled
                                                       : MediaFailure::MissingTool,
                                   MediaOperation::Artwork));
            return std::nullopt;
        }
        if (normalizationFailed) {
            fail(error, userReason(artworkError ? artworkError->kind : MediaFailure::ArtworkFailed,
                                   MediaOperation::Artwork));
            return std::nullopt;
        }
        if (!cover.isEmpty())
            artwork = {ArtworkIntent::Replace, cover};
        else if (isDummyCoverHash(read->cover))
            artwork = {ArtworkIntent::Remove, {}};
    }
    StagingNameAllocator local(m_root);
    auto &names = batch ? *batch : local;
    auto relative =
        targetFor(names, m_root, tags, false, error, probe, {}, nullptr, relativePath, *previous);
    if (!relative)
        return std::nullopt;
    const auto workingCopy = work.filePath(u"media."_s + QFileInfo(relative->relative).suffix());
    if (reflinkOrCopy(source, workingCopy) == CopyResult::Failed ||
        sha256File(workingCopy) != fingerprint) {
        fail(error, u"Cannot copy the verified staging media"_s);
        return std::nullopt;
    }
    if (!writeAndVerify(workingCopy, tags, artwork, m_media, error, process, false) ||
        readDevice(error) != device)
        return std::nullopt;
    do {
        if (!publicationAllowed(process.cancelled(), error))
            return std::nullopt;
        int failure = 0;
        if (publishRewrite(m_root, relativePath, relative->relative, workingCopy, fingerprint, work,
                           error, &failure)) {
            relative->finish(true);
            if (relative->relative != relativePath)
                names.release(relativePath);
            return StagedItemChange{relative->relative, read->tags.artist(), tags.artist()};
        }
        relative->finish(false);
        if (!refreshPublishConflict(names, relative->relative, failure))
            return std::nullopt;
        relative = targetFor(names, m_root, tags, false, error, probe, {}, nullptr, relativePath,
                             *previous);
    } while (relative);
    return std::nullopt;
}

namespace {

struct RemovedFile {
    QString token, relativePath, trashPath;
    QByteArray hash;
};

std::optional<QList<RemovedFile>> loadUndoFiles(const SqliteStore &db, const QString &token) {
    auto stmt = db.prepare("SELECT token, path, trash, hash FROM staging_undo "
                           "WHERE (? = '' OR token = ?) ORDER BY rowid DESC");
    if (!stmt || !SqliteStore::bind(stmt.get(), 1, token) ||
        !SqliteStore::bind(stmt.get(), 2, token))
        return std::nullopt;
    QList<RemovedFile> rows;
    int rc;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.append({SqliteStore::text(stmt.get(), 0), SqliteStore::text(stmt.get(), 1),
                     SqliteStore::text(stmt.get(), 2), SqliteStore::blob(stmt.get(), 3)});
    return rc == SQLITE_DONE ? std::optional(std::move(rows)) : std::nullopt;
}

bool insertUndoFile(const SqliteStore &db, const RemovedFile &file) {
    auto stmt = db.prepare("INSERT INTO staging_undo VALUES (?, ?, ?, ?)");
    return stmt && SqliteStore::bind(stmt.get(), 1, file.token) &&
           SqliteStore::bind(stmt.get(), 2, file.relativePath) &&
           SqliteStore::bind(stmt.get(), 3, file.trashPath) &&
           SqliteStore::bind(stmt.get(), 4, file.hash) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool removeUndoFile(const SqliteStore &db, const RemovedFile &file) {
    auto stmt = db.prepare("DELETE FROM staging_undo WHERE token = ? AND path = ?");
    return stmt && SqliteStore::bind(stmt.get(), 1, file.token) &&
           SqliteStore::bind(stmt.get(), 2, file.relativePath) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

} // namespace

std::optional<QUuid> StagingFolder::unstage(const QString &relativePath, QString *error,
                                            const QUuid &batch) {
    if (!readDevice(error))
        return std::nullopt;
    const auto path = existingItem(m_root, relativePath, error);
    if (path.isEmpty())
        return std::nullopt;
    const SqliteStore db(statePath(m_root));
    if (!db.isOpen() || !db.exec(undoSchema) || !db.exec("BEGIN IMMEDIATE")) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto id = batch.isNull() ? QUuid::createUuid() : batch;
    RemovedFile file{id.toString(QUuid::WithoutBraces), relativePath, {}, {}};
    const auto expected = sha256File(path);
    if (const auto failure = trashVerifiedFile(path, expected, file.trashPath, file.hash)) {
        fail(error, failure->diagnostic.isEmpty() ? u"Cannot move staging item to desktop Trash"_s
                                                  : failure->diagnostic);
        return std::nullopt;
    }
    if (!insertUndoFile(db, file) || !db.exec("COMMIT")) {
        const auto problem = db.error();
        const auto rollback = restoreVerifiedTrashFile(file.trashPath, path, file.hash);
        fail(error, rollback ? problem + u"; file remains in Trash: "_s + file.trashPath : problem);
        return std::nullopt;
    }
    return id;
}

static bool canRestoreUnstagedFile(const QString &root, const RemovedFile &file) {
    if (!mediaKindForStagingPath(file.relativePath) && !isStagingPlaylistPath(file.relativePath))
        return false;
    const QFileInfo source(file.trashPath);
    const QFileInfo target(QDir(root).filePath(file.relativePath));
    auto parent = parentPart(file.relativePath);
    while (!parent.isEmpty()) {
        const QFileInfo directory(QDir(root).filePath(parent));
        if (directory.exists() || directory.isSymLink())
            break;
        parent = parent.contains(u'/') ? parentPart(parent) : QString();
    }
    return source.isFile() && !source.isSymLink() && !target.exists() && !target.isSymLink() &&
           safeDirectory(root, parent, false);
}

std::optional<StagingFolder::UnstageUndo> StagingFolder::unstageUndo(QString *error) const {
    if (!readDevice(error))
        return std::nullopt;
    const SqliteStore db(statePath(m_root));
    const auto rows = db.isOpen() && db.exec(undoSchema) ? loadUndoFiles(db, {}) : std::nullopt;
    if (!rows) {
        fail(error, db.error());
        return std::nullopt;
    }
    UnstageUndo result;
    int latestCount = 0;
    for (const auto &file : *rows) {
        if (!canRestoreUnstagedFile(m_root, file))
            continue;
        if (!result.tokensByPath.contains(file.relativePath))
            result.tokensByPath.insert(file.relativePath, file.token);
        if (result.latestToken.isEmpty()) {
            result.latestToken = file.token;
            result.latestTitle = QFileInfo(file.relativePath).completeBaseName();
        }
        latestCount += file.token == result.latestToken;
    }
    if (latestCount > 1)
        result.latestTitle = u"%1 items"_s.arg(latestCount);
    return result;
}

static bool restoreUnstagedFile(const QString &root, const RemovedFile &file, QString *error) {
    if (!canRestoreUnstagedFile(root, file) ||
        !safeDirectory(root, parentPart(file.relativePath), true))
        return fail(error, u"Trashed item or destination is no longer available"_s);
    const auto target = QDir(root).filePath(file.relativePath);
    if (const auto failure = restoreVerifiedTrashFile(file.trashPath, target, file.hash))
        return fail(error, failure->diagnostic.isEmpty()
                               ? userReason(failure->kind, MediaOperation::Inspect)
                               : failure->diagnostic);
    return true;
}

bool StagingFolder::undoUnstage(const QUuid &token, QString *error, QStringList *restored) {
    if (!readDevice(error))
        return false;
    if (token.isNull())
        return fail(error, u"Undo token is unknown or expired"_s);
    const SqliteStore db(statePath(m_root));
    const auto rows = db.isOpen() && db.exec(undoSchema)
                          ? loadUndoFiles(db, token.toString(QUuid::WithoutBraces))
                          : std::nullopt;
    if (!rows)
        return fail(error, db.error());
    if (rows->isEmpty())
        return fail(error, u"Undo token is unknown or expired"_s);
    bool complete = true;
    for (const auto &file : *rows) {
        if (!restoreUnstagedFile(m_root, file, error)) {
            complete = false;
            continue;
        }
        if (restored)
            restored->append(file.relativePath);
        if (!removeUndoFile(db, file))
            return fail(error, db.error());
    }
    return complete;
}

std::optional<SavedLibraryTrack>
StagingFolder::saveToLibrary(const QString &relativePath, const QString &folder,
                             const LibraryIndex &index, QString *error, StagingNameAllocator *batch,
                             const MediaProcess &process) const {
    const auto path = publishToLibrary(relativePath, folder, index, error, batch, process);
    if (!path)
        return std::nullopt;
    const auto item = index.indexFile(folder, *path, error);
    return SavedLibraryTrack{*path, item ? item->id : QString{}};
}

std::optional<QString> StagingFolder::publishToLibrary(const QString &relativePath,
                                                       const QString &folder,
                                                       const LibraryIndex &index, QString *error,
                                                       StagingNameAllocator *batch,
                                                       const MediaProcess &process) const {
    if (!readDevice(error))
        return std::nullopt;
    const auto source = existingMedia(m_root, relativePath, error);
    if (source.isEmpty())
        return std::nullopt;
    const auto root = absolute(folder);
    const auto folders = index.folders(error);
    if (!folders)
        return std::nullopt;
    const auto target = std::find_if(folders->cbegin(), folders->cend(), [&](const auto &entry) {
        return entry.available && entry.path == root;
    });
    if (target == folders->cend() || !safeDirectory(root, {}, false)) {
        fail(error, u"Choose a connected and indexed library folder"_s);
        return std::nullopt;
    }
    const auto kind = *mediaKindForStagingPath(relativePath);
    std::optional<MediaError> probeError;
    auto probe = readMediaProbe(m_media.readers, source, &probeError, process);
    if (probeError) {
        fail(error, userReason(probeError->kind, MediaOperation::Inspect));
        return std::nullopt;
    }
    probe.inputPath = source;
    const auto problem = mediaProblem(probe, kind);
    if (!problem.isEmpty()) {
        fail(error, problem);
        return std::nullopt;
    }
    if (!libraryKindFor(probe, target->kind)) {
        fail(error, u"This library folder does not accept this media kind"_s);
        return std::nullopt;
    }
    const auto read = m_media.readers.tags(source, probe.container);
    if (!read) {
        fail(error, u"Cannot read staging tags"_s);
        return std::nullopt;
    }
    bool reused = false;
    StagingNameAllocator local(root);
    auto &names = batch ? *batch : local;
    const auto tags = normalizedTags(read->tags, source, kind);
    auto relative = targetFor(names, root, tags, true, error, probe, source, &reused);
    if (!relative)
        return std::nullopt;
    while (relative) {
        const auto path = QDir(root).filePath(relative->relative);
        if (!publicationAllowed(process.cancelled(), error))
            return std::nullopt;
        int failure = 0;
        if (reused || reflinkOrCopy(source, path, false, &failure) != CopyResult::Failed) {
            relative->finish(true);
            return path;
        }
        relative->finish(false);
        if (!refreshPublishConflict(names, relative->relative, failure)) {
            fail(error, u"Cannot copy staging item to library"_s);
            return std::nullopt;
        }
        relative = targetFor(names, root, tags, true, error, probe, source, &reused);
    }
    return std::nullopt;
}

namespace {

QString copyFailureKey(CopyFailure failure) {
    switch (failure) {
    case CopyFailure::Read:
        return u"fingerprint-unreadable"_s;
    case CopyFailure::Changed:
        return u"fingerprint-changed"_s;
    case CopyFailure::Cancelled:
        return mediaFailureKey(MediaFailure::Cancelled);
    case CopyFailure::NoSpace:
        return stagingFullKey();
    case CopyFailure::Write:
        return mediaFailureKey(MediaFailure::Io);
    case CopyFailure::None:
        break;
    }
    return {};
}

// A backup is on the local disk, where a reflink saves the space of a second copy.
HashedCopy copyBackupMedia(const QString &source, const QString &target) {
    if (reflinkOrCopy(source, target) == CopyResult::Failed)
        return {CopyFailure::Read, {}};
    const auto hash = sha256File(target);
    return {hash.isEmpty() ? CopyFailure::Read : CopyFailure::None, hash};
}

HashedCopy copyDeviceMedia(const QString &source, const QString &target,
                           const DeviceTrackCheck &expected, const CopyDeviceMedia &copy,
                           const MediaProcess &process, ImportedCopy &result) {
    const OpenMediaGeneration opened(source, true);
    if (opened.identity && expected.generation && !expected.generation->sameFile(*opened.identity))
        return {CopyFailure::Changed, {}};
    result.readAt = QDateTime::currentSecsSinceEpoch();
    QElapsedTimer timer;
    timer.start();
    const auto copied = copy(opened, target, [&](QByteArrayView chunk) {
        result.bytesRead += quint64(chunk.size());
        if (expected.read)
            expected.read(quint64(chunk.size()));
        return !process.cancelled();
    });
    if (result.bytesRead)
        result.readNsecs = timer.nsecsElapsed();
    return copied;
}

// Inspects a published file like a staging scan would. The result belongs to exactly the file that
// was moved there: anything else at that path is left for the scan.
void inspectImportedFile(const QString &path, const FileGeneration &moved, MediaKind kind,
                         ProbeResult probe, const QString &probedBy, const StagingMedia &media,
                         const MediaProcess &process, ImportedCopy &result) {
    const OpenMediaGeneration opened(path, true);
    if (!opened.identity || !moved.sameMovedObject(*opened.identity))
        return;
    const auto inspected =
        inspectStagingMedia(media, path, opened.descriptorPath(), kind, opened.identity->size,
                            std::move(probe), std::nullopt, probedBy, process);
    if (!opened.unchanged())
        return;
    result.generation = opened.identity->key();
    if (!process.cancelled()) // A cancelled inspection may lack its cover.
        result.inspection = inspected.payload;
}

// The work copy has a temporary name, so its probe is not worth a row in the shared cache.
ProbeResult probeWorkCopy(const LibraryReaders &readers, const QString &copy, const QString &source,
                          std::optional<MediaError> &error, const MediaProcess &process) {
    if (readers.probe)
        return readMediaProbe(readers, copy, &error, process);
    auto probe = probeMedia(copy, error, process);
    if (error)
        process.logFailure(source, *error);
    return probe;
}

} // namespace

std::optional<QString>
StagingFolder::importDeviceTrack(const QString &sourcePath, TrackTags tags, bool sourceIsBackup,
                                 QString *error, StagingNameAllocator *batch,
                                 const MediaProcess &process, QString *failureKind,
                                 const DeviceTrackCheck &expected, ImportedCopy *imported) const {
    const bool music = tags.kind == MediaKind::Music;
    const auto rejectKey = [&](const QString &key) {
        if (failureKind)
            *failureKind = key;
        fail(error, importFailureReason(key));
        return std::optional<QString>{};
    };
    const auto reject = [&](MediaFailure failure, bool unknownContainer = false) {
        return rejectKey(importFailureKey(failure, music && unknownContainer));
    };
    ImportedCopy local;
    auto &result = imported ? *imported : local;
    result = {};
    if (failureKind)
        *failureKind = mediaFailureKey(MediaFailure::Io);
    if (!readDevice(error))
        return std::nullopt;
    if (process.cancelled())
        return reject(MediaFailure::Cancelled);
    const auto source = absolute(sourcePath);
    const QTemporaryDir work(QDir(m_root).filePath(u".iput/import-XXXXXX"_s));
    if (!work.isValid()) {
        const auto failure = workDirectoryFailure(work.errorString());
        result.stagingFailed = failure == CopyFailure::Write;
        return rejectKey(copyFailureKey(failure));
    }
    const auto suffix = QFileInfo(source).suffix();
    const auto copy = work.filePath(suffix.isEmpty() ? u"media"_s : u"media."_s + suffix);
    const auto copied =
        sourceIsBackup ? copyBackupMedia(source, copy)
                       : copyDeviceMedia(source, copy, expected, m_media.copy, process, result);
    result.stagingFailed = copied.failure == CopyFailure::Write;
    if (copied.failure != CopyFailure::None)
        return rejectKey(copyFailureKey(copied.failure));
    if (!expected.fingerprint.isEmpty() && copied.sha256 != expected.fingerprint)
        return rejectKey(copyFailureKey(CopyFailure::Changed));

    // From here on only the local copy is read.
    const auto tool = scanToolKey(m_media);
    std::optional<MediaError> probeError;
    auto probe = probeWorkCopy(m_media.readers, copy, source, probeError, process);
    // Nobody knows which ffprobe answered if it was replaced meanwhile.
    const auto probedBy = scanToolKey(m_media) == tool ? tool : QString{};
    if (process.cancelled())
        return reject(MediaFailure::Cancelled);
    if (probeError)
        return reject(probeError->kind, true);
    probe.inputPath = copy;
    if (const auto refusal = importRefusal(probe, tags.kind)) {
        if (refusal->certain && !probedBy.isEmpty())
            result.refusal = {copied.sha256, refusal->reason, probedBy};
        return rejectKey(refusal->reason);
    }
    StagingNameAllocator localNames(m_root);
    auto &names = batch ? *batch : localNames;
    tags = normalizedTags(tags, source, tags.kind);
    auto relative = targetFor(names, m_root, tags, false, error, probe);
    while (relative) {
        const auto destination = QDir(m_root).filePath(relative->relative);
        if (process.cancelled())
            return reject(MediaFailure::Cancelled);
        int failure = 0;
        if (const auto moved = publishWorkCopy(copy, copied.sha256, destination, &failure)) {
            relative->finish(true);
            result.fingerprint = copied.sha256;
            inspectImportedFile(destination, *moved, tags.kind, std::move(probe), probedBy, m_media,
                                process, result);
            return relative->relative;
        }
        relative->finish(false);
        if (!refreshPublishConflict(names, relative->relative, failure)) {
            return failure == ENOSPC || failure == EDQUOT ? rejectKey(stagingFullKey())
                                                          : reject(MediaFailure::Io);
        }
        relative = targetFor(names, m_root, tags, false, error, probe);
    }
    return process.cancelled() ? reject(MediaFailure::Cancelled) : std::nullopt;
}

} // namespace iput::core
