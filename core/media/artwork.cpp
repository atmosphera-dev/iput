// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/artwork.h"
#include "files/media_generation.h"
#include "media/cleanup.h"
#include "media/frame_art.h"
#include "media/probe_cache.h"
#include "media/tag_writer.h"
#include "io/bounded-read.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <utility>

namespace iput::core {
using namespace Qt::StringLiterals;

namespace {
thread_local ArtworkLookupScope *lookupScope = nullptr;

QStringList orderedSidecars(const QString &trackPath, const QSet<QString> &available) {
    const auto info = QFileInfo(trackPath);
    const auto folder = info.absolutePath();
    auto sorted = available.values();
    std::sort(sorted.begin(), sorted.end());
    QStringList result;
    for (const auto &base : {info.completeBaseName(), u"cover"_s, u"folder"_s})
        for (const auto &ext : {u"jpg"_s, u"jpeg"_s, u"png"_s, u"webp"_s})
            for (const auto &path : sorted)
                if (QFileInfo(path).absolutePath() == folder &&
                    QFileInfo(path).fileName().compare(base + u'.' + ext, Qt::CaseInsensitive) == 0)
                    result.append(path);
    // Retain the older music-library conventions after the preferred local art.
    for (const auto &path : sorted)
        if (path.compare(info.absoluteDir().filePath(u"front.jpg"_s), Qt::CaseInsensitive) == 0)
            result.append(path);
    static const QRegularExpression disc(u"\\A(?:CD|Disc) [0-9]+\\z"_s,
                                         QRegularExpression::CaseInsensitiveOption);
    if (disc.match(info.absoluteDir().dirName()).hasMatch()) {
        const auto parent = QDir(folder).filePath(u"../cover.jpg"_s);
        for (const auto &path : sorted)
            if (QDir::cleanPath(path).compare(QDir::cleanPath(parent), Qt::CaseInsensitive) == 0)
                result.append(path);
    }
    return result;
}

QStringList sidecarCandidates(const QString &trackPath) {
    const auto folder = QFileInfo(trackPath).absoluteDir();
    QSet<QString> files;
    for (const auto &entry : folder.entryInfoList(QDir::Files, QDir::Name))
        files.insert(entry.absoluteFilePath());
    const QDir parent(QDir::cleanPath(folder.filePath(u".."_s)));
    files.insert(parent.filePath(u"cover.jpg"_s));
    return orderedSidecars(trackPath, files);
}

QString sidecarIdentity(const QString &path, const QString &deviceMount) {
    const auto identity = FileGeneration::read(path);
    if (!identity)
        return {};
    if (deviceMount.isEmpty())
        return identity->key();
    const auto device = MountedFileGeneration::of(deviceMount, path, *identity);
    return device ? device->path + u':' + device->key() : QString{};
}

QByteArray readSidecar(const QString &path) {
    constexpr int maxBytes = 16 * 1024 * 1024;
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly) || file.size() > maxBytes)
        return {};
    const auto bytes = file.read(maxBytes + 1);
    const bool webp = bytes.size() >= 12 && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP";
    return (coverFormat(bytes) == CoverFormat::Unknown && !webp) || isDummyCoverHash(bytes)
               ? QByteArray()
               : bytes;
}

QString artworkCacheDirectory(const QString &directory) {
    const auto cache =
        directory.isEmpty()
            ? QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
                  .filePath(u"iput/artwork"_s)
            : directory;
    return QDir::isAbsolutePath(cache) && QDir().mkpath(cache) ? cache : QString{};
}

QString generationArtworkPath(const QString &directory, const QString &path, const QString &kind) {
    const auto generation = FileGeneration::read(path);
    if (!generation || directory.isEmpty())
        return {};
    const auto identity = QFileInfo(path).canonicalFilePath() + u':' + generation->key();
    const auto key =
        QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(directory).filePath(kind + u'-' + QString::fromLatin1(key) + u".jpg"_s);
}

bool saveArtwork(const QString &path, const QByteArray &bytes) {
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
}

QByteArray cachedVideoFrame(const QString &path, const QString &directory,
                            const MediaProcess &media, const ProbeResult *known, bool defer,
                            std::optional<MediaError> *error) {
    const auto cache = generationArtworkPath(directory, path, u"frame-v1"_s);
    if (cache.isEmpty() || media.cancelled())
        return {};
    const auto hit = readBounded(cache, InputBudget::coverArt);
    if (hit && coverFormat(hit.bytes) == CoverFormat::Jpeg)
        return hit.bytes;
    if (QFileInfo::exists(cache + u".none"_s))
        return {};
    if (defer && lookupScope) {
        const auto probe = known ? std::optional(*known) : std::nullopt;
        lookupScope->enqueue(cache, [path, directory, media, probe] {
            return !cachedVideoFrame(path, directory, media, probe ? &*probe : nullptr, false,
                                     nullptr)
                        .isEmpty();
        });
        return {};
    }
    QLockFile lock(cache + u".lock"_s);
    lock.setStaleLockTime(0); // A slow live extractor must never admit a duplicate.
    while (!lock.tryLock(100))
        if (media.cancelled() || lock.error() != QLockFile::LockFailedError)
            return {};
    const auto waited = readBounded(cache, InputBudget::coverArt);
    if (waited && coverFormat(waited.bytes) == CoverFormat::Jpeg)
        return waited.bytes;
    if (QFileInfo::exists(cache + u".none"_s))
        return {};
    std::optional<MediaError> failure;
    const auto probe = known ? *known : probeWithDefaultCache(path, &failure, media);
    const auto frame =
        failure ? std::nullopt : extractFrameArt(probe, directory, media, nullptr, &failure);
    if (error)
        *error = failure;
    if (media.cancelled() || generationArtworkPath(directory, path, u"frame-v1"_s) != cache)
        return {};
    if (frame && saveArtwork(cache, frame->jpeg))
        return frame->jpeg;
    // Do not make missing tools, I/O or cancellation permanent. A valid video
    // which has no decodable frame is remembered until its source changes.
    if (failure && failure->kind == MediaFailure::ArtworkFailed)
        saveArtwork(cache + u".none"_s, {});
    return {};
}

QByteArray decodeSidecar(const QString &path, const QByteArray &bytes, const QString &directory,
                         const MediaProcess &media) {
    if (coverFormat(bytes) != CoverFormat::Unknown)
        return bytes;
    // Bind converted sidecars to the bytes actually read, not a later stat of
    // the path (which may already name a newer image).
    const auto key = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const auto cache =
        directory.isEmpty()
            ? QString{}
            : QDir(directory).filePath(u"sidecar-v1-"_s + QString::fromLatin1(key) + u".jpg"_s);
    const auto hit = readBounded(cache, InputBudget::coverArt);
    if (hit && coverFormat(hit.bytes) == CoverFormat::Jpeg)
        return hit.bytes;
    const auto result =
        media.run({.tool = u"ffmpeg"_s,
                   .step = u"sidecar artwork"_s,
                   .file = path,
                   .args = {u"-nostdin"_s, u"-v"_s, u"error"_s, u"-i"_s, u"pipe:0"_s,
                            u"-frames:v"_s, u"1"_s, u"-c:v"_s, u"mjpeg"_s, u"-threads"_s, u"1"_s,
                            u"-f"_s, u"image2pipe"_s, u"pipe:1"_s},
                   .out = ProcessOutput::collect(),
                   .input = bytes});
    if (!result.ok() || coverFormat(result.out) != CoverFormat::Jpeg)
        return {};
    if (!directory.isEmpty())
        saveArtwork(cache, result.out);
    return result.out;
}

QByteArray renderArtworkThumbnail(const QByteArray &cover, CoverFormat format,
                                  const MediaProcess &media, const QString &source) {
    const auto result =
        media.run({.tool = u"ffmpeg"_s,
                   .step = u"artwork thumbnail"_s,
                   .file = source,
                   .args = {u"-v"_s, u"error"_s, u"-f"_s, u"image2pipe"_s, u"-c:v"_s,
                            format == CoverFormat::Png ? u"png"_s : u"mjpeg"_s, u"-i"_s,
                            u"pipe:0"_s, u"-frames:v"_s, u"1"_s, u"-vf"_s,
                            u"scale=128:128:force_original_aspect_ratio=decrease"_s, u"-c:v"_s,
                            u"png"_s, u"-threads"_s, u"1"_s, u"-f"_s, u"image2pipe"_s, u"pipe:1"_s},
                   .out = ProcessOutput::collect(),
                   .idleMs = 5000,
                   .input = cover});
    return result.ok() ? result.out : QByteArray{};
}
} // namespace

ArtworkLookupScope::ArtworkLookupScope() : m_previous(lookupScope) {
    lookupScope = this;
}
ArtworkLookupScope::~ArtworkLookupScope() {
    lookupScope = m_previous;
}
void ArtworkLookupScope::enqueue(const QString &key, std::function<bool()> task) {
    if (!m_keys.contains(key)) {
        m_keys.insert(key);
        m_tasks.append(std::move(task));
    }
}
bool ArtworkLookupScope::complete() {
    bool changed = false;
    for (const auto &task : std::exchange(m_tasks, {}))
        changed |= task();
    return changed;
}

QString artworkSidecarGeneration(const QString &trackPath, const QString &deviceMount) {
    QStringList identities;
    for (const auto &sidecar : sidecarCandidates(trackPath))
        identities.append(sidecarIdentity(sidecar, deviceMount));
    return identities.join(u'|');
}

QString sourceArtworkGeneration(const QString &trackPath) {
    const auto generation = FileGeneration::read(trackPath);
    return generation ? generation->key() + u':' + artworkSidecarGeneration(trackPath) : QString{};
}

ArtworkSource resolveArtworkSource(const QString &trackPath, MediaKind kind, bool hasEmbeddedArt,
                                   const QSet<QString> &sidecars) {
    if (hasEmbeddedArt)
        return {ArtworkKind::Embedded, {}};

    if (!trackPath.startsWith(u'/') || trackPath.endsWith(u'/') || trackPath.contains(u'\0'))
        return {};

    const auto preferred = orderedSidecars(trackPath, sidecars);
    if (!preferred.isEmpty())
        return {ArtworkKind::File, preferred.first()};
    if (kind == MediaKind::MusicVideo)
        return {ArtworkKind::VideoFrame, trackPath};
    return {};
}

QByteArray readArtworkCover(const QString &trackPath, MediaKind kind, const QByteArray &embedded,
                            const MediaProcess &media, const QString &cacheDirectory,
                            const ProbeResult *probe, bool defer,
                            std::optional<MediaError> *error) {
    if (error)
        error->reset();
    if (coverFormat(embedded) != CoverFormat::Unknown && !isDummyCoverHash(embedded))
        return embedded;
    if (!QDir::isAbsolutePath(trackPath) || !QFileInfo(trackPath).isFile())
        return {};
    const auto directory = artworkCacheDirectory(cacheDirectory);
    for (const auto &path : sidecarCandidates(trackPath)) {
        const auto bytes = readSidecar(path);
        const auto cover =
            bytes.isEmpty() ? QByteArray{} : decodeSidecar(path, bytes, directory, media);
        if (!cover.isEmpty())
            return cover;
    }
    return resolveArtworkSource(trackPath, kind, false).kind == ArtworkKind::VideoFrame
               ? cachedVideoFrame(trackPath, directory, media, probe, defer, error)
               : QByteArray{};
}

QString cacheArtworkThumbnail(const QString &cacheDirectory, const QByteArray &cover,
                              const MediaProcess &media, const QString &source) {
    const auto format = coverFormat(cover);
    if (format == CoverFormat::Unknown || !QDir::isAbsolutePath(cacheDirectory) ||
        !QDir().mkpath(cacheDirectory))
        return {};
    const auto key = QCryptographicHash::hash(cover, QCryptographicHash::Sha256).toHex();
    const auto path = QDir(cacheDirectory).filePath(QString::fromLatin1(key) + u".png"_s);
    const QFileInfo existing(path);
    if (existing.isFile() && !existing.isSymLink() && existing.size() > 0)
        return path;
    if (existing.isSymLink())
        return {};
    const auto png = renderArtworkThumbnail(cover, format, media, source);
    if (coverFormat(png) != CoverFormat::Png)
        return {};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit())
        return {};
    return path;
}

} // namespace iput::core
